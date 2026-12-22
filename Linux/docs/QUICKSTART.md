# Quick start

**presentmon** captures Vulkan present timing and optional system metrics while you run a game or benchmark.

**Requirements:** glibc 2.35 or newer (Ubuntu 22.04 is the oldest supported Ubuntu; Debian 12+, Arch, CachyOS, Bazzite, and SteamOS also work). Check with `getconf GNU_LIBC_VERSION`. `install.sh` refuses to install on an older glibc.

1. Extract the release tarball.
2. `cd presentmon-<version>/`
3. Optional: `./install.sh` (portable by default; or single install at **`/opt/presentmon/`**, replaces any prior install). Uninstall: **`sudo /opt/presentmon/uninstall.sh`**
4. Run a capture (spawn mode):

```bash
./presentmon --duration 30 --summary --outname ./my-run -- /path/to/vulkan-app --args
```

Bundled validation workload (Vulkan Wayland/XCB):

```bash
./presentmon --duration 30 --summary --outname ./pb2-run -- ./presentbench2 --wsi wayland
```

The Vulkan layer must stay in **`vklayer/`** next to the **`presentmon`** binary (default layout in this package).

Check the build: `./presentmon --version`

Full usage: see **USER_GUIDE.md** in this directory.
