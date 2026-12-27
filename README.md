# Remote Toy

Машинка с управлением через сеть.
На ПК поднимается WebSocket-сервер на Python: принимает команды
от геймпада и отправляет их клиенту — ESP32 с камерой.
Клиент отправляет обратно картинку с камеры, она отображается
в окне сервера.

## Плата
AI Thinker ESP32-CAM + драйвер MX1508

## IDE
Arduino

## Пакет плат для esp32
2.0.17

## Библиотеки

### Arduino IDE
- [arduinoWebSockets](https://github.com/Links2004/arduinoWebSockets)
- [ArduinoJson](https://github.com/bblanchon/ArduinoJson/tree/7.x)

### Python
- Pillow
- websockets
- pygame
