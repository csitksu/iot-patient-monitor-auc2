# Wiring Diagram & Pin Mapping

## Arduino UNO R4 WiFi Connections

| Peripheral | Peripheral Pin | Arduino UNO R4 WiFi Pin | Notes |
|---|---|---|---|
| **DuinoPeak ECG/EMG Shield** | Analog Out (Jumper Ch.1) | `A0` | 14-bit ADC (`analogReadResolution(14)`) |
| **DuinoPeak ECG/EMG Shield** | `5V` / `GND` | `5V` / `GND` | Stacked directly on UNO headers |
| **MAX30102 Sensor (Purple Module)** | `VCC` / `GND` | `3.3V` / `GND` | Shared I2C optical sensor |
| **MAX30102 Sensor** | `SDA` / `SCL` | `A4` / `A5` | I2C Address `0x57` |
| **LCD 2004 (HW-061 PCF8574T)** | `VCC` / `GND` | `5V` / `GND` | Blue backlight 20x4 display |
| **LCD 2004 (HW-061 PCF8574T)** | `SDA` / `SCL` | `A4` / `A5` | I2C Address `0x27` (or `0x3F`) |
| **Red SOS Push Button** | `NO` / `COM` | `D2` / `GND` | Uses `INPUT_PULLUP` (Active LOW) |
| **Mini Power Bank (5V)** | `USB-A Output DC-5V` | `5V` / `USB-C` | Portable isolated power supply |

## Electrical Safety & Logic-Level Notes

1. **ECG Electrical Isolation (CRITICAL):** Never connect the USB cable to a mains-grounded PC or wall adapter while ECG electrodes are attached to a human body. Use the portable battery pack exclusively during demonstrations.
2. **I2C Voltage Compatibility:** Check pull-up resistors on the purple MAX30102 breakout board. When sharing the I2C bus with a 5V LCD 2004 PCF8574T adapter, adding a bi-directional 3.3V–5V I2C logic level shifter is recommended for long-term hardware reliability.
3. **Power Bank Auto-Shutoff:** Some mini power banks automatically power off if load current drops below ~50–80 mA during sleep modes. Keep Wi-Fi active or add periodic keep-alive load pulses when deploying eco mode.
