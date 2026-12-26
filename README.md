<p align="center"><img src="assets/banner.png" alt="ProsperoPresence: your PS5 game, live on your Discord profile"></p>

Play a game on your jailbroken PS5, and your friends see it on Discord. By itself.

| The app on your PC | What your friends see |
| :---: | :---: |
| <img src="assets/client.png" alt="The ProsperoPresence app" width="380"> | <img src="assets/discord.png" alt="The game on a Discord profile" width="380"> |

## You need

- A **jailbroken PS5** with its ELF loader on
- A **PC** (Windows or Linux) on the same Wi-Fi or network as the PS5
- The **Discord app**, open on that PC (not Discord in the browser)

## Set it up

### 1. Download two files

Get them from the [**Releases page**](https://github.com/gitzetazero/ProsperoPresence/releases):

- `prosperopresence.elf` is for the PS5
- `prosperopresence-windows.exe` is for your PC (on Linux: `prosperopresence-linux`)

> **Releases page empty?** Open the [Actions page](https://github.com/gitzetazero/ProsperoPresence/actions?query=branch%3Amain+is%3Asuccess),
> click the top line, scroll down, and download **payload** and **windows** (or **linux**). You need to be
> signed in to GitHub. Unzip both.

### 2. Find your PS5's address

On the PS5, open **Settings › Network › Connection Status › View Connection Status**.
Look for the **IPv4 address**. It looks like `192.168.1.18`.

### 3. Send the file to the PS5

Jailbreak the PS5 first, as you always do. Then pick one way:

- **Easiest:** open `prosperopresence.elf` with [PS5 Payload Manager](https://github.com/itsPLK/ps5-payload-manager).
- **From Windows:** open **PowerShell**, paste this, change the address to yours, and press Enter:

```powershell
$ip = "192.168.1.18"
$file = "$HOME\Downloads\prosperopresence.elf"
$b = [IO.File]::ReadAllBytes($file)
$c = New-Object Net.Sockets.TcpClient($ip, 9021)
$c.GetStream().Write($b, 0, $b.Length); $c.Close()
```

### 4. Open ProsperoPresence on the PS5

A new **ProsperoPresence** tile appears in the PS5's **Media** section. Open it. It shows your PS5's address
and a code, for as long as you need. The code is like a password between your PS5 and your PC.

<img src="assets/ps5-page.png" alt="The ProsperoPresence page on the PS5, with the address and the pairing code" width="560">

### 5. Open the app on your PC

1. Type the address from the TV in **PS5 IP address**.
2. Type the code from the TV in **Pairing code**.
3. Press **Start**.

<img src="assets/setup.png" alt="The app with the address and the code filled in" width="360">

You can leave everything else as it is.

Two green dots? **Done!** Start a game and look at your Discord profile.

**Next time**, only do step 3 again after each jailbreak, and press **Start**. The app remembers the rest.

## Something's wrong?

| You see | Do this |
| --- | --- |
| **Console: not reachable** | Is the PS5 on? Did you do step 3 after the last jailbreak? Is the address right? |
| **Pairing code missing or wrong** | Press **Stop**, check the code, press **Start**. Open the ProsperoPresence tile on the PS5 to see it. |
| **I lost the code** | Open the ProsperoPresence tile on the PS5. |
| **There's no tile on the PS5** | Do step 3 again. Still none? Open the PS5's browser and go to `http://127.0.0.1:8056`. |
| **The tile opens, but the page doesn't load** | The PS5 was restarted. Jailbreak it and do step 3 again. |
| **I want a new code** | On the PS5, delete the folder `/data/prosperopresence`, then do step 3 again. You get a new code. |
| **Older payload** | Download both files again. They must be the same version. |
| **Discord: not reachable** | Open the Discord app on your PC. |
| **Both dots are green but Discord shows nothing** | In Discord, open **Settings › Activity Privacy** and turn on sharing your activity. |

Still stuck? [Tell us here](https://github.com/gitzetazero/ProsperoPresence/issues).

## Good to know

- **Does it work on my PS5?** **Yes on firmware 14.42 with ElNino**, tested on a real console. 14.23 and
  14.40 should work too, but nobody has confirmed them yet. The project it comes from was tested on 13.42.
- **Is it private?** What your PS5 and PC say to each other is encrypted, and only a PC with your code can
  connect. ProsperoPresence never asks for your Discord password. To find names and covers, the app looks
  the game up on sites such as Discord, PlayStation, and Wikipedia.
- **Want more?** Settings, movies, emulators, the command line and building it yourself are in the
  [details page](docs/DETAILS.md).

## Legal

**Not official.** ProsperoPresence is an independent fan project. It is not made, approved
or supported by Sony or Discord. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment,
and "Discord" is a trademark of Discord Inc. They, and all game names and covers, belong to their owners
and are only used here to say what the software works with.

**Use it at your own risk.** Jailbreaking can break your console's warranty or the terms you accepted, get
your console or account banned, or damage the console. Whether it is allowed depends on where you live, and
checking that is up to you. Only use this on a console you own.

**No warranty.** The software comes as it is, with no warranty of any kind. As far as the law allows, its
authors are not liable for any damage, data loss, ban or other problem from using it. The full wording is
in sections 15 to 17 of the [licence](LICENSE).

**No piracy.** This project contains no games, no Sony software or keys, and no jailbreak. It doesn't copy or
unlock games, and it isn't meant to help anyone who does.

**Rights holders:** if something here is yours and shouldn't be, please
[open an issue](https://github.com/gitzetazero/ProsperoPresence/issues).

## Credits and licence

ProsperoPresence is a changed version of
[PS5 Rich Presence for Discord](https://github.com/3SXOPE/PS5-Rich-Presence-for-Discord) 1.0.4 by **3SXOPE**,
which is built on [presence5](https://github.com/AmineWallah/presence5) by **AmineWallah**. The changes by
gitzetazero started in December 2026: newer firmware, the encrypted connection, the name and the look.
[Everyone else to thank](docs/DETAILS.md#credits).

Free software under the [GNU General Public License](LICENSE), version 3 or later. You may use, change and
share it, as long as you keep it under the same licence, keep the credits, and share your source code too.
