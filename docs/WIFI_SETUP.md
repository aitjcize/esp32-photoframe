# WiFi Setup

A frame with no WiFi network saved starts a setup hotspot and shows a
**Scan to connect** QR code on its screen. There are three ways to give it
your network. All boards can join **2.4 GHz** networks. The XIAO ESP32-C5
can also join **5 GHz** networks.

## Companion app (recommended)

1. Install the ESP Frame app:
   - **iOS**: [App Store](https://apps.apple.com/tw/app/esp-frame/id6762510995?l=en-GB)
   - **Android**: [Google Play](https://play.google.com/store/apps/details?id=com.aitjcize.espframe) (free); for early access to new features, join the [beta testers Google Group](https://groups.google.com/g/esp32-photoframe-app-testers)
2. Tap **+** on the home screen and allow Bluetooth access. If the app
   finds the same frame over WiFi and Bluetooth, it lists it once and
   prefers Bluetooth.
3. Select the frame and scan its **Scan to connect** code in ESP Frame.
   Bluetooth setup uses this code to authenticate and encrypt the exchange.
   Your phone can stay on its WiFi network.
4. Pick your network and enter the password, or choose **Hotspot** to keep
   the frame's own network. The frame tests your network before saving.

Bluetooth setup is available only while the frame is in setup mode. It uses
the onboard radio and needs no Bluetooth wake module. To use the setup
hotspot instead, choose **Use WiFi hotspot instead** or skip Bluetooth
access. Android lists setup hotspots. On iOS, scan the code with Camera,
join the hotspot, then return to ESP Frame.

## Setup hotspot and browser

1. The frame's hotspot is named after it, e.g. `PhotoFrame - A1B2C` (the
   suffix comes from the frame's MAC address). It is password-protected, with a
   random password, so a look-alike hotspot nearby can't be the one you send
   your WiFi password to. The password stays the same until setup finishes, or
   until you hold the wake key for 5 seconds.
   If the frame went to sleep before you finished, press its wake key: the
   hotspot comes back, and the QR code on the screen still works.
2. Scan the QR code on the frame's screen with your phone's camera: it joins
   the hotspot with the password filled in.
3. The setup page opens as a captive portal; if it doesn't, open
   `http://192.168.4.1`.
4. Pick your network and enter its password. The frame tests the connection
   and saves it only if it works.

## Hotspot mode (no WiFi network)

Where there is no WiFi to join, choose **Hotspot** on the setup
page. The frame then keeps its own hotspot instead:

- Press the wake key and it starts the hotspot, with the same name; the
  picture stays on the screen. Its password is the setup hotspot's from the
  day you chose this mode, kept from then on, so the phone that set it up
  rejoins by itself (the app offers to save it on Android).
- The web interface is at `http://192.168.4.1` (a phone usually opens it on
  joining). It sets the frame's clock from your phone or computer.
- Scheduled rotation shows the photos stored on the frame, without turning
  WiFi on. Image URL rotation, Home Assistant and firmware update checks need
  a network and wait until the frame is on one.
- To put it on a WiFi network later, use **Settings > Network > Switch to
  Home WiFi**: the frame tries the network while its hotspot stays up and
  switches only if it can join. It then shows the same "setup complete"
  screen as after setup, with a QR code for its address.
- Switching to the hotspot from **Settings** gives it a new password, shown
  there with a QR code to join it. A frame with an SD card also shows that QR
  code on its first hotspot wake, and puts the picture back when it goes to
  sleep.
- To let in another phone, hold the wake key for 5 seconds: setup opens again,
  as below, with a QR code carrying a new password. Choosing the hotspot again
  keeps that password, which also shuts out phones that knew the old one.

## SD card (boards with an SD card slot)

1. Create a file named `wifi.txt` at the root of the SD card, or in a
   `config/` folder, containing:
   ```
   YourWiFiSSID
   YourWiFiPassword
   MyPhotoFrame
   ```
   - Line 1: network name (SSID)
   - Line 2: password
   - Line 3: frame name (optional, defaults to "PhotoFrame")
   - Plain text, no quotes or extra formatting
2. Insert the card and power on the frame. It reads the file, saves the
   network and connects.
3. The frame deletes `wifi.txt` once it has read it.

## Tailscale (experimental)

An ESP32-S3 frame or a Bloomin8 Canvas 13.3" Gen 2 can join your private network using [MicroLink 2.3.0](https://components.espressif.com/components/camm2325/microlink/versions/2.3.0), an unofficial client. It is off by default. [Third-party notices](MICROLINK-NOTICES.txt) cover MicroLink and its bundled WireGuard implementation.

1. Connect the frame to home WiFi with internet access. For initial setup, keep it awake on USB power and use a trusted LAN. The local web interface uses plain HTTP.
2. Open **Settings → Network**. A device password is optional: without one, everyone on your tailnet or home WiFi can change the frame's settings.
3. Choose **Enable Tailscale** and confirm the restart. The settings page retries while the frame reboots. Choose **Sign in to Tailscale** and approve the frame in your browser. Keep the sign-in link private.
4. Check for **Connected** and the frame’s Tailscale IPv4 address. Limit [tailnet access](https://tailscale.com/docs/features/access-control/grants) to the devices and ports you need. Open the awake frame at its tailnet address, for example `http://100.85.10.2`.
5. For private downloads, run Tailscale directly on the image server. Use its full Tailscale name or IPv4 address in your image URL, for example `http://nas.tail12345.ts.net:8080/image` or `http://100.85.10.3:8080/image`. Use the final URL without redirects. Keep the correct port and path for your server. The same addressing works for Home Assistant notifications.

The client supports IPv4 peers, up to 16 at once. Use full names ending in `.ts.net` or addresses in [100.64.0.0/10](https://tailscale.com/docs/reference/reserved-ip-addresses). A short name such as `nas` is looked up on your home network instead. Routes advertised by other nodes are outside this integration. HTTPS still uses the frame's existing certificate checks.

A sleeping frame is offline. On a scheduled wake, only a tailnet image or Home Assistant destination starts the tunnel. Both share a 20-second startup wait, including the handshake with each peer. Connection time and extra traffic can reduce battery life. Test your schedule on USB first. Connection status alone cannot confirm a peer is reachable.

**Disable Tailscale** keeps the local identity. **Forget identity** also erases the keys and peer cache on restart. Remove the frame separately in the Tailscale admin console. After first enabling Tailscale, the frame reserves that IPv4 range and `.ts.net` names for the tunnel even if disabled, to avoid sending private requests over regular WiFi. Change any saved URLs that need to keep working without the tunnel. The standalone hotspot never starts the client.

## Changing the WiFi network

To change the network or password, hold the [wake key](../README.md#buttons)
for 5 seconds while the frame is awake. If the frame is asleep, press and
release the key once to wake it first.

On the **XIAO EE02, EE03, EE04 and EE05**, use Button 3. On the **XIAO ESP32-C5**,
use the optional button between D0 (GPIO1) and GND. Without a button,
briefly connect D0 to GND to wake the frame, disconnect it, then reconnect it
for 5 seconds while the frame is awake. Disconnect it when setup starts.
The C5's BOOT button cannot wake the frame.

The frame forgets only its WiFi network and password and restarts into the
setup hotspot above. The app and the setup page fill in its current name and
network settings, and every other setting is kept.

## "Wi-Fi password rejected"

When the network turns the saved password down, the frame shows a
**Wi-Fi password rejected** screen, keeps the password and tries again every
minute. It never opens the setup hotspot by itself, because a look-alike access
point can reject the password on purpose to push the frame into setup mode. If
the password really changed, hold the wake key for 5 seconds as above.
