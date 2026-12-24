# Board profiles

Placeholder. A board profile maps logical pin names (I2C, onewire, SPI, ADC, NeoPixel, DHT) to the GPIOs of one
adapter board, so that drivers and device code never name a GPIO directly.

The format is decided together with the configuration layer in phase 2 of
[the firmware plan](../../../docs/cpp-firmware-plan.md), and the first profile comes with the breadboard pin map in
phase 6. Nothing in this folder is built yet.
