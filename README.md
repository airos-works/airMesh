# airMesh

airMesh is a native [MeshCore](https://github.com/meshcore-dev/MeshCore) companion for air/OS. It uses the same radio session on the desktop, on a tablet and in the compact phone view. A connected radio handles the mesh traffic. You can use Bluetooth LE or USB without internet access.

**Upgrade from beta 1 before using Bluetooth.** Repeated pairing on older air/OS builds can stop the input server while it watches the Bluetooth bond directory. Beta 2 stages new bonds outside that directory and keeps the encrypted connection open after pairing. If the radio is already listed as paired, choose **Connect** and leave the PIN blank.

Beta 2 still needs field testing with physical radios. The test suite uses a simulated peer, and it checks creation and replacement of pairing records in a temporary directory.

<img src="docs/desktop.png" width="71%" alt="Desktop channel conversation with a simulated radio"> <img src="docs/phone.png" width="25%" alt="Mobile conversation list with the same simulated radio">

## Install and connect

Download the [HPKG for your architecture](https://github.com/airos-works/airMesh/releases) and open it in air/OS. Launch **airMesh** from Applications. This build needs air/OS hrev60207-5095 or compatible newer system libraries, including Mobile Kit, the LE Bluetooth APIs and libcrypto 3.

Use the connection that matches your **companion radio** firmware. Repeater and room server firmware run other roles on the mesh. Close any other companion client connected to the radio first.

* **Bluetooth** — Enable Bluetooth in system preferences and wake the radio. Choose Bluetooth, select your radio by name and address, then choose Connect. Enter the radio's six-digit PIN. The [RAK WisMesh Tag BLE companion build](https://github.com/meshcore-dev/MeshCore/blob/0ec908371c9e3e6c9244edff323990cfcf794a88/variants/rak_wismesh_tag/platformio.ini) defaults to `123456` unless changed. On subsequent connections, leave the PIN blank to reuse the system bond. Re-enter it to pair again. The peer must support legacy passkey entry, bonding, the Nordic UART service and an ATT MTU of at least 179. Secure Connections-only devices are unsupported.
* **USB** — Use a data cable and USB companion firmware. Select the serial port and choose Connect. airMesh uses 115200 baud, 8N1. A charging cable or a USB connection to BLE-only firmware may not expose a companion port.
* **TCP** — Enter the radio host and port (default 5000). Use only on a trusted network. This protocol sends messages, commands and channel keys in plaintext.

## A first conversation

1. Check the radio name and battery after sync. Use **Radio** for device information, sensor readings, clock sync and settings. Check your local network's frequency, bandwidth, spreading factor, coding rate and transmit power before transmitting.
2. Open **Public** or use **Add** to join a hashtag channel, join by key, create a private channel or add a contact. Public and hashtag channels are readable by others who know the name. Share a private channel key only through a trusted channel.
3. Type a message and press Enter or choose **Send**. The counter measures UTF-8 bytes. Group messages show when the radio accepted them. A direct message can also show the acknowledgement time. If the connection drops, check the conversation before resending.
4. Use **Details** for local history search, contact information, favourites, paths, sharing and remote telemetry. Room servers and repeaters offer login and commands. Check the contents of an advert before sending it, including any location. GPS and companion console actions appear on protocol 14 or newer and depend on firmware and hardware.

Desktop shows the conversations and transcript together. On a narrow phone, use the back button to return to the list. Changing presentation preserves unsent drafts during the session. Notifications can be muted from **Radio**.

## Privacy and scope

airMesh saves up to 2,000 messages per radio in **unencrypted** files under `~/config/settings/airMesh/`. Use Details to clear a conversation. The last connection and preferences are saved in `~/config/settings/airMesh_prefs`. Bluetooth bonds are managed in the system bond store. airMesh does not save pairing PINs or channel secrets in its preferences. Keys you copy can remain on the clipboard.

The app runs while open. It includes no background service, firmware flasher or identity backup tool. Settings and console commands can change your radio.

## Build and test

On air/OS with the matching development headers, including private Bluetooth headers, a C++17 compiler and OpenSSL development files, run `make`. The executable is `build/native/airMesh`.

For Linux cross-builds, set `AIROS_SDK` to the SDK root (default `/data1/airos/sdk`) containing an `env.sh` for each architecture. Beta 2 used SDK revision `8213a2d446`.

```sh
tools/package.sh x86_64
tools/package.sh arm64
tools/native-test.sh x86_64
```

Packages go to `artifacts/`. On the corresponding air/OS guest, run the resulting `build/x86_64/Native /system/apps/airMesh` after installation. It checks the Mobile Kit resource, bond storage permissions, repeated bond replacement and matching and mismatched passkeys with a simulated peer.

Run `make check` on a C++17 host with OpenSSL development files. The tests cover framing, protocol parsing, telemetry, asynchronous responses, validation and GATT discovery. Run `python3 tests/companion.py` for a local test companion on loopback port 5000. Connect to it via TCP, using `10.0.2.2` from QEMU user networking or `127.0.0.1` on the same machine. The fixture supplies fictional conversations and simulated acknowledgements. It never transmits over radio.

See [LICENSE](LICENSE) and [NOTICE](NOTICE) for licensing and artwork credits.
