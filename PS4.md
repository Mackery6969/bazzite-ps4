# Bazzite for PS4 Linux

`bazzite-ps4` is `bazzite-deck` (KDE Plasma + Game Mode) with the changes a
PS4 needs. Unlike flat PS4 rootfs tarballs it keeps Bazzite's ostree layout,
so `bootc upgrade` and the Game Mode update button keep working.

## How it boots

The PS4 cannot run GRUB or Bazzite's initramfs. The Linux payload kexecs a PS4
kernel (`bzImage`) and an initramfs from `/data/linux/boot`, adding the
console's HDD key and GPU firmware to it. The initramfs mounts the Linux root
and runs its `/sbin/init`:

- internal installs: `/user/home/linux.img` on the PS4's own drive, an ext4
  image that GattoDev's [initramfs-ps4](https://github.com/GattoDev-debug/initramfs-ps4)
  unlocks and mounts;
- external installs: an ext4 partition labelled `psxitarch` on a USB drive.

On a `bazzite-ps4` install, `/sbin/init` in that filesystem is a small shim
(`/bazzite/init`, run by a static busybox). It:

1. picks the newest ostree deployment from `/boot/loader/entries`
   (`bazzite.entry=N` on the kernel command line picks another one),
2. bind-mounts it with `/var`, a read-only `/usr` and `/sysroot` the way
   `ostree-prepare-root` would,
3. adds the deployment's `ostree=` argument to a bind-mounted
   `/proc/cmdline`, because bootc and rpm-ostree find the booted deployment
   through it,
4. pivots into the deployment and starts systemd.

`bazzite-ps4-sync-init.service` copies the shim from each new image onto the
partition, so updates to it ship like any other change.
`bazzite-ps4-growfs.service` grows the filesystem to fill `linux.img`.

## What differs from bazzite-deck

| Change | Why |
| --- | --- |
| Mesa rebuilt with the Liverpool/Gladius patch (x86_64 + i686), from this repo's `mesa-*` releases | radeonsi and RADV don't know the PS4 GPU otherwise, and its FLAT memory instructions hang, which froze games |
| Game Mode runs gamescope inside KWin when the kernel has no atomic modesetting | gamescope can't drive the PS4's HDMI output itself, which otherwise means a black screen |
| `image-name` is `bazzite-deck-ps4` | Bazzite's setup scripts remove autologin on images without `deck` in the name |
| `bluetooth.disable_ertm=1` ships as a default kernel argument, and `tmpfiles.d` applies the setting | Bazzite's first-boot setup would otherwise add the argument and reboot out of Linux; arguments from the image never reach the PS4's kernel |
| `runcon` removed from Bazzite's `os-update` | PS4 kernels have no SELinux, so Game Mode's update button did nothing |
| `bazzite-ps4-menu-key` service | opens the Steam menu with a tap of the Windows key, and turns the home button of controllers that send it as a keyboard "home page" key (GameSir over Bluetooth) into a real guide button |
| Mouse cursor hides after 3 seconds in Game Mode | KWin's own cursor stayed on screen while using a controller |
| `steamos-manager` gets a stand-in for tracefs | PS4 kernels have no tracing; without it the service exits, and "Switch to Desktop" goes with it |
| `cardwire` replaced by a small script, `cardwired` off | it needs a kernel feature PS4 kernels don't have, and Game Mode starts Steam through it |
| `uupd.timer` enabled | daily automatic updates, which bazzite-deck leaves off |
| PS4 entries in `amdgpu.ids` | GPU name |
| composefs off (`prepare-root.conf`) | PS4 kernels have no EROFS or fs-verity |
| (SELinux stays configured but is inactive) | PS4 kernels are built without LSMs; keeping the policy lets bootc label files when installing from an SELinux host |
| `ps4fc.service` + `ps4fancontrol` | fan threshold over `/dev/icc`; set with `sudo ps4fancontrol --set 70` |
| tuned defaults to `throughput-performance-bazzite` | keeps the CPU governor at `performance` instead of Fedora's `balanced` |
| udev rule forcing GPU DPM level `high` | full GPU clocks when the kernel has DPM enabled |
| restarts keep the running kernel (`bazzite-ps4-restart.service`) | a real restart leaves Linux for the PS4's own system |
| greenboot and bootupd units disabled | they drive GRUB, which the PS4 does not use |
| first boot creates `bazzite` / `ps4linux` (UID 1000) | no installer on the console; Game Mode autologin uses UID 1000 |
| `bazzite-ps4-test` | checks the console and makes a report to share |
| first boot grows the root filesystem | internal installs start from a minimal image |

## Kernel

Use any PS4 kernel for your southbridge. Recommended: rmuxnet's
[Strawberry kernels](https://gitlab.com/rmuxnet/linux/-/releases), **General**
profile, Aeolia/Belize build. 7.1.x adds overlayfs, which Podman, Distrobox
and Waydroid want. The RAM/VRAM split is set by the payload, not the OS.

### Game Mode

gamescope can only drive a display through atomic modesetting, which amdgpu
only has in its newer display code (DC). PS4 kernels use the legacy code,
because the driver for the PS4's DisplayPort-to-HDMI chip is only hooked up
there. Booting with `amdgpu.dc=1` turns atomic on but loses that driver, so
expect no picture.

So at login `game-session` checks for atomic modesetting
(`has-atomic-kms`). Without it, KWin owns the display and the normal Game Mode
(gamescope, Steam's Deck UI, the overlay and frame limiter) runs full screen
inside it. With it, for example on a future kernel with the HDMI chip hooked up
to DC, gamescope drives the display itself. If Game Mode ends within a minute
three times in a row, Plasma starts instead.

Logs: `journalctl -b`, and `journalctl --user -b -u 'gamescope-session-plus@*'`.

## Install to the PS4's internal drive

Linux lives in one file, `/user/home/linux.img`, on the PS4's storage. The
installer fills it with zeros first, so its size is really taken from the PS4
side (a sparse file would let PS4 games eat the space Linux expects).

On a Linux PC with Podman, in this repo:

```sh
just build-ps4-image        # bazzite-ps4.ext4.xz; asks for sudo and,
                            # optionally, WiFi details to preconfigure
just build-ps4-initramfs    # initramfs.cpio.gz: initramfs-ps4 + installer
```

The image holds a bootc deployment in a minimal ext4 filesystem. A filesystem
image keeps file capabilities (gamescope, newuidmap) that the stock installer's
busybox `tar` would drop. If you preconfigured WiFi, the image contains that
password, so don't share it.

GattoDev's initramfs-ps4 is no longer on GitHub, so the download in
`build-ps4-initramfs` fails. Give it an `initramfs.cpio.gz` you already have
instead, for example the one in `/data/linux/boot` on the PS4:
`just build-ps4-initramfs new.cpio.gz old.cpio.gz`.

Over FTP (GoldHEN, port 2121):

1. `/data/linux/boot/`: keep your `bzImage`; rename the old
   `initramfs.cpio.gz` to keep a backup and upload the new one.
2. `/user/system/boot/`: upload `bazzite-ps4.ext4.xz`.
3. `/user/system/boot/`: upload `bazzite-install.conf` containing one line,
   `SIZE=650` (GB for Bazzite; at least 32, and 20 GB always stays free for
   the PS4). This file starts the install.

Launch the `linux-1024mb.bin` payload. The initramfs unlocks the drive, sees
`bazzite-install.conf`, reserves the space (about 10 seconds per GB on the
stock drive, so roughly 2 hours for 650 GB), writes Bazzite, renames the file
to `bazzite-install.done` and boots. No keyboard needed. If it fails, the file
becomes `bazzite-install.failed` and the rescue shell opens.

To reach the console over the network without a keyboard, also upload
`bazzite-network.conf` to `/user/system/boot/` (each line is optional):

```
WIFI_NAME=My network
WIFI_PASSWORD=secret
SSH_KEY=ssh-ed25519 AAAA...
```

Every boot copies it into the installed Bazzite. `SSH_KEY` turns on SSH for
user `bazzite`, with key logins only. The file holds your WiFi password, so
keep it out of this repo.

To give Bazzite less space after all, upload `bazzite-shrink.conf` with a line
such as `SIZE=500` to the same folder before Bazzite's first boot. The initramfs
cuts `linux.img` down once and renames the file. After the first boot has grown
the filesystem it refuses.

Manual alternative: from the initramfs rescue shell run `install-bazzite.sh`,
which asks for the size and an `erase` confirmation.

After the first boot, a `linux-2048mb.bin` payload gives the GPU more memory.

## Install to a USB drive

From a Linux PC with Podman, with the drive attached:

```sh
just install-ps4 /dev/sdX2
```

This **erases** the partition, formats it as ext4 labelled `psxitarch`,
deploys the image with `bootc install to-filesystem --bootloader none`, and
installs the shim. Both initramfs builds boot a `psxitarch` USB partition.

## Updating

Bazzite updates itself once a day in the background, or at the next start if
the PS4 was off (`uupd.timer`). The Game Mode update button, the Bazzite Updater
app, `ujust update` and `sudo bootc upgrade` update it right away. Restart
to switch to the new version. `sudo bootc rollback` swaps back to the previous
one.

The kernel and initramfs in `/data/linux/boot` are not part of the image and
don't update with it.

## Restarting

A real restart ends in the PS4's own system, and getting back takes the
jailbreak and the payload. So every restart (Steam's menu, Plasma, `systemctl
reboot`, updates) stays in Linux: `bazzite-ps4-restart.service` shuts everything
down as usual, sets up the newest deployment and has systemd start it with the
kernel that is already running
([soft-reboot](https://www.freedesktop.org/software/systemd/man/latest/systemd-soft-reboot.service.html)).
If that can't be set up, the console restarts for real.

Because the kernel keeps running, such a restart doesn't fix a stuck GPU and
doesn't load a new `bzImage`. For those, or to go back to the PS4's own system,
shut down, or run `sudo bazzite-ps4-full-restart`.

`tests/ps4-restart/run.sh` checks this on the real image without a PS4.

## Checking a console

**Bazzite PS4 Test** is in the Steam library (Non-Steam) a few minutes after
the first Steam login. It works with a controller:

- **Check everything** tests the TV, services, storage, Wi-Fi, updates,
  Bluetooth, controllers, USB, CPU, sound and GPU, and ends with a report.
- **Shader scenes** shows pixel shaders, compute shaders and textured 3D with
  FPS, GPU time and CPU use on screen.
- **CPU and GPU use**, **Controllers** and **Sound** are for a closer look.

The report leaves out network names, passwords, keys, addresses and the user
name. Scan its QR code to copy it to a phone, or read
`~/.local/state/bazzite-ps4-test/report.txt`. Over SSH,
`bazzite-ps4-test --report` runs the checks that need no TV.

The GPU tests run in their own program and the riskiest come last. One of them
uses 64-bit buffer addresses, which froze the GPU with older PS4 drivers. If a
test takes the console down, the app names it at the next start.

Sources: `ps4_test_app/` (Vulkan program and shaders) and
`system_files/ps4/usr/libexec/bazzite-ps4/test-app/` (the rest).

## CI

- `build_ps4_mesa.yml`: every 6 hours, checks Terra's Mesa version. When there
  is no `mesa-<version>-<release>.ps4.fcNN` release yet, it builds the SRPM
  with `spec_files/mesa-ps4/make-srpm.sh`, rebuilds it with `mock` for x86_64
  and i686 in parallel, publishes the RPMs as that release, then triggers the
  image build. No accounts or secrets beyond the default `GITHUB_TOKEN`.
- `build_ps4.yml`: every 6 hours, rebuilds `ghcr.io/mackery6969/bazzite-ps4`
  when upstream pushes a new `bazzite-deck`. Pushes from the `ps4` branch.
  The image build fails with a clear message if the Mesa release for the base
  image's Terra version doesn't exist yet; the next Mesa run fixes that.

The first time, run **Build PS4 Mesa** by hand from the Actions tab, and make
the `bazzite-ps4` package public under your GitHub profile's Packages after the
first image push so the PS4 can pull updates without logging in.

## Credits

Internal installs use GattoDev's
[initramfs-ps4](https://github.com/GattoDev-debug/initramfs-ps4).
Mesa patch from [DionKill/ps4-video-archlinux](https://github.com/DionKill/ps4-video-archlinux)
(based on centi07/arch-ps4-aur). Fan control from
[JKeyRandom/ps4fancontrol](https://github.com/JKeyRandom/ps4fancontrol),
derived from Ps3itaTeam's. Kernels by rmuxnet, crashniels, feeRnt and the
PS4 Linux community.
