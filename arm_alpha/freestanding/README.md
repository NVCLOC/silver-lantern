# Silver Lantern freestanding ARM runtime

One `-nostdlib` armv5te soft-float ELF: the portable product over the SIMULATED 30D
services, with the canonical Silver Lantern GUI and its own target support. No crt0, libc,
libm, `rdimon`, semihosting or dynamic linking; `libgcc.a` is the only archive.

```sh
make                 # build/sl_rt_ft.elf (ARM)
make host            # the same sources + entry for the host reference run
make check           # qemu-arm and host: byte-identical transcript + LCD frame
make clean
```

The authoritative driver is `tools/freestanding_check.py` (two builds, ELF/closure/memory/
stack/reproducibility gates, behaviour comparison, records, negative controls):

```sh
python3 tools/freestanding_check.py --gate-only
python3 tools/freestanding_check.py --controls
python3 tools/freestanding_check.py --record --require-clean
```

Unsupported features are disabled by construction: there is no CF backend, no card and no
file service in this image, so the concurrent policy withholds every file capability and
Live View/Fusion remain disabled with a reason. This is not a firmware image and is not
deployable. See `docs/FREESTANDING_RUNTIME.md`.
