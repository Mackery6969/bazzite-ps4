# Bazzite for PS4

[Bazzite](https://bazzite.gg/) for jailbroken PlayStation 4 consoles. It boots
to Steam's Game Mode, has the KDE Plasma desktop, and is built to keep
Bazzite's automatic updates.

> [!WARNING]
> **This is an early project, tested on one console.** There is no easy
> installer yet. Installing takes a jailbroken PS4, a Linux PC and some manual
> steps, and it writes to the PS4's internal drive. Back up anything you want
> to keep.

> [!IMPORTANT]
> **AI-generated content.** The PS4 code and documentation here, including this
> README, were made with AI. See [AI disclosure](#ai-disclosure).

This is an unofficial community project. It is not made or supported by
Bazzite, Universal Blue, Valve or Sony, so please don't report PS4 problems to
them.

## What works

Last updated 30 December 2026. Everything here comes from one PS4 with a
**Belize** southbridge, Bazzite on the internal drive, and the Strawberry
7.3.4 kernel. Some of these results came from test fixes applied by hand. The
fixes have since been added to the repo, but not all of them have been
confirmed from a normal install yet.

| Feature | Status |
| --- | --- |
| Booting from the internal drive | Works |
| Game Mode on the TV | Works at 1080p |
| Games | Two confirmed: Plants vs. Zombies: Replanted (through Proton) and Celeste (native Linux) |
| Sound | Works in Plants vs. Zombies: Replanted |
| Wi-Fi | Works |
| DualShock 4 over Bluetooth | Works |
| GameSir Cyclone Pro over Bluetooth | Works, but had to be connected by hand the first time |
| Home button on the GameSir, Windows key on a keyboard | Open the Steam menu |
| USB controllers and keyboards | Work; the keyboard took a few minutes to respond the first time |
| Updates | An update installed from the command line works; the Game Mode update button and daily automatic updates are not confirmed yet |
| Restarting | Goes back to the PS4's own system, so Linux has to be started again from there |
| Sleep | Not supported by the kernel |
| Disc drive, Ethernet | Not tested |
| Aeolia and Baikal consoles, PS4 Pro | Not tested |
| Installing to a USB drive | Not tested |

## Installing

The steps are in [PS4.md](../PS4.md), along with how it boots, how updates
work and what differs from regular Bazzite. An easier installer is planned for
when everything above is confirmed working.

- The first start creates the user `bazzite` with the password `ps4linux`.
  That password is public, so change it with `passwd`.
- The PS4 kernel and initramfs are separate files on the console. They don't
  update with Bazzite.
- The downloads on Bazzite's website are for PCs and handhelds and won't start
  on a PS4.

## Checking your console

**Bazzite PS4 Test** is an app in the image that checks the TV, controllers,
sound, network, CPU and GPU, then makes a report you can share. The app is new
and hasn't been run on a PS4 yet. [PS4.md](../PS4.md#checking-a-console)
explains how to use it.

## AI disclosure

This project uses generative AI heavily, and we want you to know that before
you run it on your console.

- **What was made with AI:** all of this project's own PS4 work, from the first
  commits in October 2026 on. That covers the fixes, scripts, test app and
  documentation, and our change to the Mesa graphics driver that stops games
  from freezing the PS4's GPU.
- **Which commits say so:** since 29 December 2026 the work has been written
  mostly by [Claude](https://claude.com/claude-code), an AI made by Anthropic,
  and those commits have a `Co-Authored-By: Claude` line. The October 2026
  commits were made with AI too, but aren't labelled.
- **What a person does:** [Mackery](https://github.com/Mackery6969) decides
  what gets built, tries it on their own PS4 and merges the changes.
- **What that means for you:** AI-written code can be wrong in ways that are
  easy to miss. Where something hasn't been tested on a real console, we try
  to say so.
- **What the AI did not write:** Bazzite and the other projects listed below
  are their authors' work. The PS4 kernel is used exactly as its author
  released it, with no code from this project added.

If you wrote something used here and have a concern about it, please contact
[Mackery](https://github.com/Mackery6969).

## Credits

This project stands on other people's work:

- **[Bazzite](https://github.com/ublue-os/bazzite)** and
  [Universal Blue](https://universal-blue.org/), the system this is built on.
- **[Strawberry PS4 Linux](https://gitlab.com/rmuxnet/linux)** by rmux
  (Dievas), the kernel we test with. It builds on work by fail0verflow,
  whitehax0r, crashniels, feeRnt and many others, listed in
  [its credits](https://gitlab.com/rmuxnet/linux#credits).
- **GattoDev**, for initramfs-ps4, which unlocks the internal drive and starts
  Linux from it.
- **[DionKill](https://github.com/DionKill/ps4-video-archlinux)** and centi07,
  for the Mesa patch that adds the PS4's GPU, which ours extends.
- **[JKeyRandom](https://github.com/JKeyRandom/ps4fancontrol)** and Ps3itaTeam,
  for the fan control.
- Everyone in the PS4 Linux and PS4 homebrew communities who made running
  Linux on this console possible.

## License

This repository uses the [Apache License 2.0](../LICENSE), the same as Bazzite.
The projects it builds on, such as Mesa and the PS4 kernel, keep their own
licenses.

Bazzite's own README, about Bazzite in general, is [here](../README.md).
