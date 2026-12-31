#pragma once
// Copy this file to settings.h and fill it in. Git ignores settings.h; keep it private.

// Your 2.4 GHz Wi-Fi. Leave the password empty to have the board list the networks it can see.
#define WIFI_SSID     "your-2.4GHz-network"
#define WIFI_PASSWORD ""

// The PC's wired address (reserve it in your router) and your network's broadcast address.
#define PC_IP_ADDRESS         192, 168, 1, 50
#define LAN_BROADCAST_ADDRESS 192, 168, 1, 255

// The PC's Ethernet MAC address, from: Get-NetAdapter
#define PC_MAC_ADDRESS        0x00, 0x11, 0x22, 0x33, 0x44, 0x55
