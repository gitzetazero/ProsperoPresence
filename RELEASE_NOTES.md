# ProsperoPresence

A fork of [PS5 Rich Presence for Discord](https://github.com/3SXOPE/PS5-Rich-Presence-for-Discord) v1.0.4 by 3SXOPE, based on [presence5](https://github.com/AmineWallah/presence5) by AmineWallah.

## What's new in 1.2.0

- **A tile on the PS5.** ProsperoPresence in the Media section shows the pairing code, the console's address and whether your PC is connected.
- The payload is called `prosperopresence` in the console's list of processes.

## What's new in 1.1.0

- **Encrypted connection.** The PS5 and the PC now only talk to each other, after typing a pairing code from the TV once. Before, anyone on the network could read what you were playing or stop the payload.
- **Firmware 14.23, 14.40 and 14.42.** The payload is built with a newer PS5 payload SDK. Tested on a real console with 14.42 (ElNino); 14.23 and 14.40 aren't confirmed yet.
- **ElNino** can be picked in **Show with it**.
- **New name.** The files are now `prosperopresence.elf`, `prosperopresence-windows.exe`, `prosperopresence-cli.exe`, `prosperopresence-linux` and `prosperopresence-linux-cli`.

## Coming from PS5 Rich Presence

Your settings carry over: they stay in the same `presence5` folders. Quit the old app first, then send the new payload; it replaces the one that is running. Update both: the new app and the new payload don't talk to older ones.

For earlier changes, see the [original project's releases](https://github.com/3SXOPE/PS5-Rich-Presence-for-Discord/releases).
