# Smart Curtains - ESP32

Умные шторы с веб-интерфейсом, датчиками света, температуры, влажности и сценариями.

## Features
- Web interface for control
- Real-time data via WebSocket
- Light, temperature, humidity sensors
- Scenarios: light level, time, temperature, humidity
- Position saving in EEPROM
- Works in AP mode or connects to WiFi

## Hardware
- ESP32
- Stepper motor (28BYJ-48 + ULN2003)
- DHT22 sensor
- Photoresistor (on pin 34)
- EEPROM for data storage

## Pins
| Function | Pin |
|----------|-----|
| STEP_PIN | 13  |
| DIR_PIN  | 14  |
| ENABLE_PIN | 27 |
| PHOTO_PIN | 34 |
| DHT_PIN  | 15  |

## Installation
1. Install libraries: `Bonezegei_DHT22`, `ArduinoJson`, `WebSockets`
2. Select board: ESP32 Dev Module
3. Upload code
4. Open Serial Monitor (115200 baud) to get IP address
5. Open browser and go to `http://<IP>`

## License
MIT
