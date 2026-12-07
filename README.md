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
If needed, you can also monitor it by adding `monitor` after the command to monitors the output made by the software for debugging purpose
```bash
idf.py -p <USB_PORT> flash monitor
```

After flashing, the ESP32 starts a Wi-Fi hotspot (`Maggot-ESP32-Setup`, default password `mag32000`) and shows its IP (`192.168.4.1`) on the LCD for 20 seconds on every boot before cycling temperature, humidity, and status.

To configure it:
1. Connect your phone or computer to the `Maggot-ESP32-Setup` hotspot with password `mag32000`.
2. Open `http://192.168.4.1` in your browser.
3. Scan and connect to your Wi-Fi network. Saved networks are remembered so the ESP32 can reconnect automatically on future boots.
4. Set your MQTT broker host, port, username, password, and topics (all blank by default), then save. You can also adjust the publish/LCD intervals and change the hotspot password (minimum 8 characters).
Note: You also can use the IP from the network to access the web interface if you wan't internet

# Disclaimer
This software is purely made by Gemini Hydrogen with Antigravity. The code derives from an old arduino code.
Any kind of problems can occurs, and if you encounter it, make sure to report it.
