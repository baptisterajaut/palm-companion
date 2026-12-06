# Palm Companion

Work in progress. Goal: turn a Palm Treo 650 (no SIM) into a companion for an Android phone — notifications with quick reply, incoming calls, calendar sync — with two apps talking over Bluetooth serial (SPP) using a line-based text protocol.

- `palm/` — Palm OS app (68k, prc-tools-remix + PilRC)
- `android/` — Android companion app (later)
- `protocol/` — protocol spec and shared test vectors (later)

## Palm app

Toolchain (Arch): `prc-tools-remix`, `palm-os-sdk-git`, `pilrc` from the AUR, then once as root:

```sh
palmdev-prep -d sdk-5r3
```

Build and test:

```sh
cd palm
make          # build/companion.prc
make test     # host unit tests
```

Install on the Treo over Bluetooth: `make push TREO=<bdaddr>` (connect the Treo once from the desktop Bluetooth tray first). Copying to `/PALM/Launcher/` on the SD card is untested.

## Emulator (headless)

`tools/emu.sh` runs CloudpilotEmu's native `cp-uarm` (Tungsten E2, built from source into `~/.local/bin`) inside a private Xvfb, so nothing opens on the desktop. Session and ROMs live in `roms/` (ignored by git).

```sh
tools/emu.sh start                                   # roms/e2-session.bin
tools/emu.sh cmd install "$PWD/palm/build/companion.prc"
tools/emu.sh cmd 'launch "Palm Companion"'
tools/emu.sh shot                                    # PNG of the screen
tools/emu.sh tap 317 503                             # click, window coordinates
tools/emu.sh stop
```
