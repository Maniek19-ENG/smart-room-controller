# Smart room controller (ESP32, TinyML)

My final-year project at De Montfort University, 2025/26. An ESP32 guesses
whether a room is empty, idle, active or has someone asleep in it, and switches
a light, a fan and a heater output to match. The network runs on the chip.
Sound never leaves the device: only its loudness is used.

![The breadboard prototype](docs/images/breadboard.jpg)

Status: built and running as a prototype. LEDs and a small DC motor stand in for
the light, heater and fan. No mains voltage was ever connected.

## How it works

| Part | Job |
|---|---|
| INMP441 microphone, I2S with DMA | loudness (RMS) over 512 samples at 16 kHz |
| PIR sensor | motion, held for 5 s after the last trigger |
| DHT11 | temperature and humidity, smoothed |
| LDR | dark or light |

- Core 1 reads the sensors, runs the network and drives three PWM outputs.
- Core 0 runs the web server in its own FreeRTOS task.
- A new room state counts only above 0.6 confidence and after 30 s without a change of mind.
- If Wi-Fi does not come up within 10 s, the controller carries on without the web page.

![Web page served by the ESP32](docs/images/dashboard.jpg)

## Measured on the bench

The soldered version of the board, powered over USB, checked with a multimeter:

| Rail | Reading |
|---|---|
| 3.3 V | 3.306 V |
| 5 V from USB | 4.728 V |

![Multimeter showing 3.306 V](docs/images/rail-3v3.jpg)
![Hand-soldered wiring](docs/images/soldered-board.jpg)

Running with the relay board and the motor:

![Prototype with relay board and fan](docs/images/running-with-fan.jpg)

## Pins

| Part | GPIO |
|---|---|
| Microphone SCK, WS, SD | 26, 25, 22 |
| DHT11 | 4 |
| PIR sensor | 5 |
| LDR | 32 |
| Light, fan, heater (PWM) | 18, 19, 21 |

## Schematic

![Schematic drawn in KiCad](docs/images/schematic.png)

KiCad files and a PDF are in [hardware](hardware). This is revision 2, redrawn
from the pins in the firmware, and KiCad's electrical check shows no errors. The
prototype switched the motor through a relay board. The firmware sends 5 kHz
PWM, which a relay cannot follow, so this version has a MOSFET with a flyback
diode instead. I have not built that part yet.

## Building

Arduino IDE with the ESP32 core 3.x and the DHT sensor library. Copy
`secrets.example.h` to `secrets.h` and fill in your network. The network itself
is an Edge Impulse library export, which is not included here.

## What I would do differently

- The DHT11 is slow and coarse. A BME280 on I2C would be better.
- Values shared between the cores are plain volatile variables. A queue or a mutex would be safer.
- The training set is small. I would record more data, in more than one room, before quoting an accuracy.

## License

MIT, see [LICENSE](LICENSE).
