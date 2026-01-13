# ESP32 Photo Clock (ILI9341 + SD)

ESP32 photo clock using a 2.8" ILI9341 display + SD card.
- Web UI for uploads + selecting images
- JPEG decode from SD
- NTP time with TZ/DST support

## Hardware
- [2.8" ESP32-32E Display (ILI9341 SPI)](https://www.aliexpress.com/item/1005008239809369.html)
- SD card (SPI)

## Setup
1. Put images (.jpg/.jpeg) on SD root
2. Create `/wifi.txt` on SD:
   SSID=yourwifi
   PASS=yourpass
   TZ=AEST-10AEDT,M10.1.0/2,M4.1.0/3
3. Flash the sketch

## Notes
- `wifi.txt` is ignored by git (don’t commit passwords)
- After initial setup, an IP address will be printed to the Serial Console with the IP Address of the Photo clock, head to the IP to upload images and scroll through images.
- [LCDWiki page for the display/esp32 combo I bought](https://www.lcdwiki.com/2.8inch_ESP32-32E_Display#Product_Specification)

## Dependencies

### Arduino Boards
- esp32 by Espressif Systems (tested on v2.3.7)

### Libraries
- TFT_eSPI (Bodmer)
- JPEGDecoder (Bodmer)
- Async TCP (ESP32Async)
- ESP Async Webserver (ESP32Async)

## Install
1. Arduino IDE → Boards Manager → install **esp32 by Espressif Systems**
2. Arduino IDE → Library Manager → install and install the listed dependencies
3. Configure `TFT_eSPI/User_Setup.h` for the 2.8" ESP32-32E (ILI9341, HSPI pins)
