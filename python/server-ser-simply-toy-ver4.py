import os
# Обязательно ДО импорта pygame, чтобы джойстик работал в фоне
os.environ["SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"] = "1"

import pygame
import struct
import asyncio
import websockets
import threading
import queue
import time
import logging
from io import BytesIO
from PIL import Image, UnidentifiedImageError

# Настраиваем логирование (INFO показывает подключения, WARNING только ошибки)
logging.basicConfig(level=logging.INFO, format='%(asctime)s - %(levelname)s - %(message)s')

# === Глобальные переменные ===
trim = 0
# Очередь для команд джойстика. maxsize=5 предотвращает накопление лагов
joystick_data_queue = queue.Queue(maxsize=5)
# Очередь для видео. maxsize=3: если Python не успевает, старые кадры удаляются для низкой задержки
image_bytes_queue = queue.Queue(maxsize=3)
stop_event = threading.Event()

BLACK = pygame.Color('black')
WHITE = pygame.Color('white')

class TextPrint:
    def __init__(self):
        self.reset()
        self.font = pygame.font.Font(None, 20)

    def tprint(self, screen, textString):
        textBitmap = self.font.render(textString, True, BLACK)
        screen.blit(textBitmap, (self.x, self.y))
        self.y += self.line_height

    def reset(self):
        self.x = 10
        self.y = 10
        self.line_height = 15

# === Обработчик WebSocket управления (Порт 8025) ===
# === Обработчик WebSocket управления (Порт 8025) ===
async def handler_joystick(websocket):
    logging.info("🌐 Клиент джойстика подключен на порт 8025!")
    send_count = 0
    try:
        while not stop_event.is_set():
            try:
                data = joystick_data_queue.get_nowait()
                send_count += 1
                # 🔥 ПЕЧАТАЕМ ТОЧНО ТО, ЧТО ОТПРАВЛЯЕМ (в hex и расшифровке)
                # logging.info(f"📤 Отправка #{send_count}: {data.hex()} | LED:{data[0]}, Move:{struct.unpack('<h', data[1:3])[0]}, Turn:{struct.unpack('<h', data[3:5])[0]}, Brake:{data[5]}")
                await websocket.send(data)
            except queue.Empty:
                await asyncio.sleep(0.01)
            except websockets.exceptions.ConnectionClosed:
                logging.warning("🌐 Соединение джойстика разорвано")
                break
    except Exception as e:
        logging.error(f"❌ Ошибка джойстика: {e}")
    finally:
        logging.info("🔄 Обработчик джойстика завершён")
# === Обработчик WebSocket видео (Порт 8026) ===
async def handle_image_connection(websocket):
    logging.info("📷 Клиент изображения подключен!")
    try:
        while not stop_event.is_set():
            try:
                message = await asyncio.wait_for(websocket.recv(), timeout=0.1)
                # Проверяем, что это байты и это похоже на картинку (> 1000 байт)
                if isinstance(message, bytes) and len(message) > 1000:
                    if image_bytes_queue.full():
                        try:
                            image_bytes_queue.get_nowait() # Удаляем самый старый кадр
                        except queue.Empty:
                            pass
                    image_bytes_queue.put_nowait(message)
            except asyncio.TimeoutError:
                continue
            except websockets.exceptions.ConnectionClosed:
                logging.warning("📷 Соединение видео разорвано")
                break
    except Exception as e:
        logging.error(f"❌ Ошибка видео: {e}")

# === Поток Pygame (Отрисовка + Чтение джойстика) ===
def run_pygame_loop():
    global trim
    pygame.init()
    pygame.joystick.init()

    joy = None
    if pygame.joystick.get_count() > 0:
        joy = pygame.joystick.Joystick(0)
        joy.init()
        logging.info(f"✅ Джойстик найден: {joy.get_name()}")
    else:
        logging.error("❌ Джойстик НЕ найден! Подключите геймпад.")

    screen = pygame.display.set_mode((642, 600))
    pygame.display.set_caption("🎮 FPV Controller (Binary Struct)")
    clock = pygame.time.Clock()
    textPrint = TextPrint()

    last_sent_data = None
    last_send_time = 0.0
    current_image_surface = None

    # 🔥 ЛОГИКА ПЕРЕКЛЮЧЕНИЯ СВЕТА (Тумблер)
    led_state = 0       # 0 = выкл, 1 = вкл
    prev_led_btn = 0    # Состояние кнопки в предыдущем кадре

    display_data = {"led": 0, "moved": 0, "turn": 0, "brake": 0, "trim": 0}

    running = True
    logging.info("🎨 Pygame запущен. Нажмите кнопку 4 для переключения света.")

    while running:
        for event in pygame.event.get():
            if event.type == pygame.QUIT:
                logging.info("🚪 Окно закрыто пользователем")
                running = False
                stop_event.set()
                break
            elif event.type == pygame.JOYBUTTONDOWN:
                if event.button == 10:
                    trim -= 1
                    logging.info(f"Trim: {trim}")
                elif event.button == 11:
                    trim += 1
                    logging.info(f"Trim: {trim}")

        if not running:
            break

        if joy is not None:
            try:
                # 🔥 Читаем сырые значения осей
                raw_throttle = joy.get_axis(3)
                raw_brake_axis = joy.get_axis(5)
                raw_direction = joy.get_axis(0)

                # 🔥 ФУНКЦИЯ МЁРТВОЙ ЗОНЫ (обнуляем мелкие отклонения)
                def apply_deadzone(value, deadzone=0.15):
                    if abs(value) < deadzone:
                        return 0.0
                    return value

                # Применяем deadzone 15% (стандарт для RC)
                raw_throttle = apply_deadzone(raw_throttle, 0.15)
                raw_direction = apply_deadzone(raw_direction, 0.15)

                # Теперь масштабируем в диапазон -255..255
                throttle = int(round(raw_throttle * 255))
                direction = int(round(raw_direction * 255)) + trim

                # Тормоз: ось обычно от -1 до 1, нам нужно 0..255
                # Если ось тормоза в покое = -1, то (axis+1)*127.5 даёт 0..255
                # Применяем deadzone и для тормоза
                raw_brake = apply_deadzone(raw_brake_axis + 1, 0.15)  # Смещаем в 0..2
                brake = int(round(raw_brake * 127.5))
                brake = min(brake, 255)  # Ограничиваем максимум

                # Свет
                current_led_btn = int(joy.get_button(4))
                if current_led_btn == 1 and prev_led_btn == 0:
                    led_state = 1 - led_state
                prev_led_btn = current_led_btn

                display_data = {
                    "led": led_state,
                    "moved": throttle,
                    "turn": direction,
                    "brake": brake,
                    "trim": trim
                }

                data = struct.pack('<BhhB', led_state, throttle, direction, brake)
                now = time.monotonic()

                if data != last_sent_data or (now - last_send_time >= 0.1):
                    # 🔥 НОВОЕ: печатаем ТОЛЬКО когда есть движение (любое!)
                    # if throttle != 0 or direction != 0 or brake != 0:
                        # logging.info(f"🕹️ Движение: M={throttle}, T={direction}, B={brake}")
                    if joystick_data_queue.full():
                        try:
                            joystick_data_queue.get_nowait()
                        except queue.Empty:
                            pass
                    joystick_data_queue.put_nowait(data)
                    last_sent_data = data
                    last_send_time = now
            except Exception as e:
                logging.error(f"Ошибка чтения геймпада: {e}")

        # Обработка видео (в потоке Pygame, чтобы не блокировать asyncio)
        try:
            while not image_bytes_queue.empty():
                raw_bytes = image_bytes_queue.get_nowait()
                pil_image = Image.open(BytesIO(raw_bytes)).convert("RGB")
                img_surface = pygame.image.fromstring(pil_image.tobytes(), pil_image.size, pil_image.mode)
                # Масштабируем под окно (480x360 отлично смотрится на 500x520)
                current_image_surface = pygame.transform.scale(img_surface, (640, 360)) # 16:9
        except queue.Empty:
            pass
        except Exception:
            pass # Игнорируем битые кадры, ждем следующий

        # Отрисовка
        screen.fill(WHITE)
        if current_image_surface:
            screen.blit(current_image_surface, (10, 10))

        textPrint.reset()
        textPrint.y = 380 # Смещаем текст под картинку
        textPrint.tprint(screen, "🎮 FPV Data (Binary 6-byte):")
        textPrint.tprint(screen, f"Trim: {display_data['trim']}")
        textPrint.tprint(screen, f"Moved: {display_data['moved']}")
        textPrint.tprint(screen, f"Turn: {display_data['turn']}")
        textPrint.tprint(screen, f"Brake: {display_data['brake']}")
        textPrint.tprint(screen, f"LED: {'ON' if display_data['led'] else 'OFF'}")
        textPrint.tprint(screen, f"Queue: {joystick_data_queue.qsize()}/{joystick_data_queue.maxsize}")

        pygame.display.flip()
        clock.tick(60)

    pygame.quit()
    logging.info("🎨 Pygame завершён")

# === Запуск серверов (Асинхронная часть) ===
async def start_servers():
    logging.info("🚀 Запуск серверов...")

    # 🔥 КРИТИЧЕСКИ ВАЖНО: subprotocols=["arduino"] и отключенные пинги
    # Это предотвращает конфликт с библиотекой WebSocketsClient на ESP32
    joystick_server = await websockets.serve(
        handler_joystick, "0.0.0.0", 8025,
        subprotocols=["arduino"],
        ping_interval=None,
        ping_timeout=None,
        max_size=10**7
    )
    logging.info("✅ Джойстик: 0.0.0.0:8025")

    image_server = await websockets.serve(
        handle_image_connection, "0.0.0.0", 8026,
        subprotocols=["arduino"],
        ping_interval=None,
        ping_timeout=None,
        max_size=10**7
    )
    logging.info("✅ Видео: 0.0.0.0:8026")

    # Ждем сигнала остановки от Pygame (закрытие окна)
    while not stop_event.is_set():
        await asyncio.sleep(0.1)

    logging.info("🛑 Остановка серверов...")
    image_server.close()
    joystick_server.close()
    await image_server.wait_closed()
    await joystick_server.wait_closed()
    logging.info("✅ Серверы остановлены")

def run_main():
    logging.info("🚀 Запуск FPV системы...")

    # Запускаем Pygame в отдельном потоке
    pygame_thread = threading.Thread(target=run_pygame_loop, daemon=True)
    pygame_thread.start()

    try:
        # Асинхронный цикл запускаем в главном потоке
        asyncio.run(start_servers())
    except KeyboardInterrupt:
        logging.info("\n🛑 Прервано пользователем (Ctrl+C)")
    finally:
        stop_event.set()

if __name__ == "__main__":
    run_main()
