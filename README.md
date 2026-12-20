# Palm Universal Wireless Keyboard for M5Stack Cardputer Zero

Use a Palm Universal Wireless Keyboard 3169WWZ US layout to type in apps and terminals on the Cardputer Zero. 

The `palm-ir` driver reads the **built-in infrared receiver** and sends keystrokes through the Cardputer’s built-in keyboard. 

You can leave the launcher’s keyboard settings at their defaults.

Disclaimer: This software was developed with the assistance of AI.

<img src="images/open.jpg" alt="Keyboard open" width="200">
<img src="images/close.jpg" alt="Keyboard closed" width="200">

## Install from GitHub Packages and start at boot

1. Fit two AAA batteries in the Palm keyboard, unfold it, and aim its infrared wand at the Cardputer’s receiver.
2. On **your Mac**, install ORAS with `brew install oras`. If the package is private, run `oras login ghcr.io --username YOUR_GITHUB_USERNAME` and enter a classic GitHub personal access token with `read:packages` for an account with package access. Public packages allow anonymous downloads. [ORAS installation](https://oras.land/docs/installation/) · [GitHub Packages authentication](https://docs.github.com/en/packages/working-with-a-github-packages-registry/working-with-the-container-registry#authenticating-to-the-container-registry)

3. Download `palm-ir.zip`, extract the ARM64 Linux driver and service installer, and copy them to the Cardputer. Substitute your SSH username and address in both commands.

   ```sh
   mkdir -p palm-ir-package
   cd palm-ir-package
   oras pull ghcr.io/birapjr/palm-ir:latest
   unzip -o palm-ir.zip palm-ir-aarch64 palm-ir-service
   scp palm-ir-aarch64 palm-ir-service pi@CardputerZero.local:
   ssh pi@CardputerZero.local
   ```

4. In the **Cardputer SSH session**, stop any foreground copy of the driver with **Ctrl+C**. Install the service and check its status.

   ```sh
   sudo sh ~/palm-ir-service install ~/palm-ir-aarch64
   sudo palm-ir-service status
   ```

Look for `active (running)`. Focus a text field or shell on the **Cardputer screen** and type on the Palm. You can disconnect SSH. The driver starts automatically on future boots, and service messages go to the system journal.

**Updating** uses the same download, extraction, copy, and install commands. If your working binary is already at `~/palm-ir`, you can pass that path to the installer instead. The installer uses your SSH login as the account for on-screen AltGr symbols. If the screen uses a different login, name it after the binary, for example `sudo sh ~/palm-ir-service install ~/palm-ir-aarch64 alice`.

## Manage the systemd service

Run these commands on the Cardputer, locally or over SSH. **Stop** pauses typing until you start the service again or reboot with startup enabled. **Disable** keeps it off across reboots.

| Action | Service script | Native systemd command |
| --- | --- | --- |
| Check status | `sudo palm-ir-service status` | `systemctl status palm-ir.service` |
| Stop now | `sudo palm-ir-service stop` | `sudo systemctl stop palm-ir.service` |
| Start now | `sudo palm-ir-service start` | `sudo systemctl start palm-ir.service` |
| Restart | `sudo palm-ir-service restart` | `sudo systemctl restart palm-ir.service` |
| Start now and enable at boot | `sudo palm-ir-service enable` | `sudo systemctl enable --now palm-ir.service` |
| Stop now and disable at boot | `sudo palm-ir-service disable` | `sudo systemctl disable --now palm-ir.service` |
| Follow this boot’s log | `sudo palm-ir-service logs` | `sudo journalctl -u palm-ir.service -b -f` |

Press **Ctrl+C** to leave the log viewer. The driver keeps running. The unit at `/etc/systemd/system/palm-ir.service` runs `/usr/local/bin/palm-ir --builtin --terminal-symbols /dev/lirc1`.

## Using the keyboard

Key positions follow the Palm US layout. The Cardputer’s active keyboard layout determines which characters appear in apps. Use the arrow keys directly for cursor movement. In `vi`, press **Start** or **Fn+1** to leave insert mode.

| Palm key or combination | Action |
| --- | --- |
| Start (Cmd/Win), Fn+1, or Fn+backtick | Escape |
| Fn+2 through Fn+9 | F2 through F9 |
| Fn+0, Fn+minus, Fn+equals | F10, F11, F12 |
| Fn+Left, Fn+Right | Home, End |
| Fn+Up, Fn+Down | Page Up, Page Down |
| Fn+Backspace, Fn+Delete | Delete, Insert |

### Type AltGr symbols in a shell

With the service running, open a terminal **on the Cardputer screen**. Start a symbol-enabled shell as the regular screen user selected during installation.

```sh
palm-ir --terminal
```

Keep that shell focused. Hold **AltGr**, tap **Y**, then release AltGr to type **¥**. You can run commands or open `vi` in this shell. Type `exit` to return to the original shell. Ordinary keys work in other apps while the service is running.

| AltGr + key | Symbol | AltGr + key | Symbol |
| --- | --- | --- | --- |
| B | ñ | P | £ |
| C | β | V | ¡ |
| E | € | X | ç |
| M | ¿ | Y | ¥ |
| N | Ñ | Z | µ |

## Type from SSH or view key diagnostics

For interactive forwarding, focus the target app on the **Cardputer screen**. In an **interactive SSH session**, switch from the background service to a foreground driver.

```sh
sudo palm-ir-service stop
sudo palm-ir --builtin --ssh --terminal-symbols /dev/lirc1
```

Both the Palm and your computer keyboard now type into the focused Cardputer app. SSH echoes the keystrokes. Press **Ctrl+C** before switching modes. Add `--verbose` to the same command to see timing and key-event messages in SSH. For a stream of Palm text in SSH alone, use `sudo palm-ir --ssh /dev/lirc1`.

When finished, press **Ctrl+C in SSH** to return to the prompt. Resume normal keyboard input with the service.

```sh
sudo palm-ir-service start
```

## Troubleshooting

**Nothing appears on screen.** Focus a text field, check the batteries and wand alignment, then run `sudo palm-ir-service status` and `sudo palm-ir-service logs`. The service expects the receiver at `/dev/lirc1`. If your OS numbers the devices differently, run `sudo ir-ctl -d /dev/lirc0 --features` for each available device, changing the number each time. Use the path that reports `Device can receive raw IR`. To change just the receiver at boot, use the service override below with the correct path and omit `--profile /etc/palm-ir.keys`.

**One key is missed or misidentified.** Stop the service and teach that key from SSH. This example calibrates **Enter**.

```sh
sudo palm-ir-service stop
sudo palm-ir --learn /etc/palm-ir.keys --key ENTER /dev/lirc1
```

Press Enter **on your SSH keyboard** at each prompt, then hold and release the named **Palm key** as directed. The wizard asks for two samples. Use `palm-ir --list-keys` for key names, or omit `--key ENTER` to work through the whole keyboard. The wizard saves each completed key.

To load the saved profile at boot, open the service override with `sudo systemctl edit palm-ir.service`. The first `ExecStart` line clears the installed command so the second can replace it.

```ini
[Service]
ExecStart=
ExecStart=/usr/local/bin/palm-ir --builtin --terminal-symbols --profile /etc/palm-ir.keys /dev/lirc1
```

Save, close the editor, and run `sudo palm-ir-service restart`.

**Inspect the infrared signal.** Stop the service and run `sudo palm-ir /dev/lirc1` from SSH to see how the driver identifies each press and release. Press **Ctrl+C** to leave the monitor. To save raw timings, run `sudo timeout 8s stdbuf -oL ir-ctl -d /dev/lirc1 --mode2 -r | tee palm-key.txt` and tap the key during those eight seconds. Read the capture with `palm-ir --read palm-key.txt`. When finished, start the service again.

## Other installation options

**Build on your Mac.** Run `make` from this project folder. The first build uses npm (included with Node.js) to install the pinned Zig compiler if it is missing. Copy the two files below, then follow the Cardputer SSH installation step above.

```sh
make
scp build/palm-ir-aarch64 build/palm-ir-service pi@CardputerZero.local:
ssh pi@CardputerZero.local
```

**Build on the Cardputer.** If the prebuilt ARM64 binary is unavailable, copy the project folder to the Cardputer. The driver source is in `src/`. On Raspberry Pi OS, run these commands from the project root, alongside the `Makefile`.

```sh
sudo apt install build-essential linux-libc-dev
make
sudo sh ./build/palm-ir-service install ./build/palm-ir
```

The first line in the service log and the first line before the `palm-ir --terminal` shell prompt show the running version. To change it for a new build, edit `PALM_IR_VERSION` in `src/version.h` and run `make`.

Run `make clean` to remove the contents of `build/`. Run `make` to rebuild the driver and installer.

## Publishing the package

The **Publish palm-ir.zip** workflow publishes the committed contents of `build/` to `ghcr.io/birapjr/palm-ir:latest` when the binaries or the workflow change on `main`. You can also run it from the Actions tab on `main`. Pushing a tag such as `package-0.0.2` publishes the same ZIP as both `0.0.2` and `latest`. To install a specific package version, replace `:latest` in the pull command with its version tag.

GitHub creates new container packages as private. For anonymous downloads, the package owner can change the visibility to **Public** in the package settings. [GitHub package visibility](https://docs.github.com/en/packages/learn-github-packages/configuring-a-packages-access-control-and-visibility#configuring-visibility-of-packages-for-your-personal-account)
