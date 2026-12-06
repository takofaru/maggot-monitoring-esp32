# Software for the ESP32 for Maggot Monitoring App
This is the software for the ESP32, using [esp-idf](https://github.com/espressif/esp-idf) framework.
It was intended for a project simply called [Maggot Monitoring](https://github.com/takofaru/maggot-monitoring)

# Build and Use
## Build
To build it, you need to clone the framework first then set up the environment. The guide can be seen [here](https://github.com/espressif/esp-idf#quick-reference)
After setting it up, you should get commands like idf.py and esptool. 
To build it, run
```bash
idf.py build
```

## Use
To flash it, run
```bash
idf.py -p <USB_PORT> flash
```
If needed, you can also monitor it by adding ```monitor``` after the command to monitors the output made by the software for debugging purpose
```bash
idf.py -p <USB_PORT> flash monitor
```

# Disclaimer
This software is purely made by Gemini Hydrogen with Antigravity. The code derives from an old arduino code.
Any kind of problems can occurs, and if you encounter it, make sure to report it.
