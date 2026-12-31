# ZeroMass Torque Meter ETM-1

Firmware for the
[ZeroMass Torque Meter ETM-1](https://zeromass.shop/equipment/zeromass-torque-meter-etm-1/),
a device that measures torque while winding the rubber motor of F1D, F1M and
F1L class models and shows it in real time.

The device ships with this firmware already installed. You only need this
repository to update the firmware or to build it yourself.

## Installing the firmware

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. In **Boards Manager**, install **esp32** by Espressif Systems.
3. In **Library Manager**, install **HX711** by Rob Tillaart and
   **TM1637** by Avishay Orpaz.
4. Open `firmware/torque-meter/torque-meter.ino`.
5. Connect the device over USB, select the board **XIAO_ESP32C3** and its
   port, and click **Upload**.

## License

[MIT](LICENSE) © 2026 ZeroMass
