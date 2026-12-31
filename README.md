# PC Power Switch

Turn a Windows PC on and off with Google Home, using an ESP32-S3 as a Matter switch.

- **On:** the ESP32 sends a Wake-on-LAN packet.
- **Off:** the ESP32 sends a signed request to a small listener on the PC, which shuts Windows down.
- **Status:** the ESP32 checks the PC every 5 seconds, so Google Home stays right even if you use the power button.

> **"Off" is immediate.** Apps are closed without a chance to save. For a warning period, change `$DelaySeconds` in `pc/PcPowerListener.ps1` before installing.

## You need

- An ESP32-S3 board and a USB charger to keep it powered while the PC is off
- A Google Home hub that supports Matter, such as a Nest Hub
- A Windows PC connected by Ethernet, on a network with IPv6 and 2.4 GHz Wi-Fi
- Arduino IDE with **esp32 by Espressif 4.0.0**

## Setup

1. **BIOS:** turn on wake by PCI-E and turn off ErP. Names vary by motherboard.
2. **Router:** reserve a fixed IP address for the PC.
3. **PC listener:** in PowerShell as administrator, from this folder:

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\pc\Install.ps1
   ```

   This installs the listener as a startup task, allows it through the firewall for your home network only, and writes the shared key to `PcPowerSwitch/secrets.h`.
4. **Settings:** copy `PcPowerSwitch/settings.example.h` to `settings.h` and fill it in.
5. **Flash:** open `PcPowerSwitch/PcPowerSwitch.ino` and choose:
   - Board: ESP32S3 Dev Module
   - Partition Scheme: Matter 4MB with spiffs
   - Erase All Flash Before Sketch Upload: Enabled for the first upload. It also removes any pairing.
6. **Register:** open Serial Monitor at 115200 to see the Vendor ID, Product ID and pairing code. In the [Google Home Developer Console](https://console.home.google.com), create a project and add a Matter integration of type Outlet with those IDs. Google requires this for uncertified devices.
7. **Pair:** in Google Home, choose Set up device > New device > Matter device and enter the code. Use the same Google account as in step 6.

## Troubleshooting

- **Off does nothing:** check `C:\Program Files\PcPower\listener.log`, and that the PC still has the IP address in `settings.h`.
- **On does nothing:** recheck the BIOS settings. If Wake-on-LAN can't work on your PC, drive the motherboard's power-button pins through an optocoupler and set `POWER_BUTTON_PIN` in the sketch. This fallback is untested.
- **Can't find your Wi-Fi:** leave the password empty in `settings.h`, and the board lists the 2.4 GHz networks it sees.
- **Unpair:** hold the BOOT button for 5 seconds.

## Security

The key never crosses the network, and each request is signed for one use only. `settings.h` and `secrets.h` hold your Wi-Fi password and key in plain text, so Git ignores them. Don't share them.

## Uninstall

```powershell
powershell -ExecutionPolicy Bypass -File .\pc\Install.ps1 -Uninstall
```

## License

Public domain, under [The Unlicense](LICENSE). Do anything you like with it, no credit needed.
