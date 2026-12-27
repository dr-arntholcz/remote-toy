# Remote Toy ver 4.5

Машинка с управлением через сеть.
На ПК поднимается WebSocket-сервер на Python: принимает команды
от геймпада и отправляет их клиенту — ESP32 с камерой.
Клиент отправляет обратно картинку с камеры, она отображается
в окне сервера.
Перевёл на структуру вместо json.
## Плата
AI Thinker ESP32-CAM + драйвер MX1508

## IDE
VS Code + PlatformIO

## Пакет плат для esp32
2.0.17

## Библиотеки

### VS Code + PlatformIO
- [arduinoWebSockets](https://github.com/Links2004/arduinoWebSockets)

### Python
- Pillow
- websockets
- pygame
