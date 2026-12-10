# THIRD_PARTY_LICENSES

Silver Lantern is distributed under **GPLv2** to stay compatible with the reused projects.
No Canon firmware bytes are committed to this repository; only addresses/strings derived
from a firmware update the operator legally owns.

| Component | Upstream | License | Use here |
|---|---|---|---|
| Magic Lantern (`vxworks` branch, 5DC/40D platforms) | magiclantern.fm / reticulatedpines/magiclantern_hg_02 | GPLv2 | Boot method, VxWorks glue patterns, task/menu model — adapted, not copied verbatim |
| Magic Lantern installer tools (`eos_tools_v11`, decrypt/dissect/assemble) | frantony/magic-lantern | GPLv2 / CHDK-forum tools | FIR handling reference; our `tools/fir_*.py` are clean re-implementations of the documented algorithm |
| 400plus | github.com/400plus/400plus | GPLv2 | VxWorks libc shim patterns, menu/scripting ideas |
| 350D extra-features / `bootflg2` | github.com/sporadic-a/350d-extra-features (CHDK forum, maiohwmai/Peabody) | forum-published source | BOOTDISK-flag enabler reference only |
| TkDND 2.10.3 (vendored `libtkdnd2.10.3` binaries), via `tkinterdnd2` (wrapper version not recorded in the vendored copy) | github.com/petasis/tkdnd, tkinterdnd2 packaging | TkDND permissive (Petasis); MIT (wrapper) | Vendored desktop drag-and-drop runtime under `desktop/vendor/tkinterdnd2` for Windows/Linux x64 and arm64; no engine or camera use |
| Vulkan-Headers (C headers only, 1.3.275) | github.com/KhronosGroup/Vulkan-Headers | Apache-2.0 | Vendored under `engine/experimental/superresolution/gpu/vulkan/third_party/vulkan/include` for the optional desktop SR backend; no embedded-engine or camera use |
| FIR "fw2" key tables | PAR 2007 "30D Firmware Decrypter" (CHDK forum) | published reverse-engineering tables | decryption of the operator's own firmware |

## Our own code
`engine/`, `payload/`, `tools/fw_analyze.py`, `firmware/stubs/` (derived address data) — GPLv2.
The freestanding target support (`arm_alpha/freestanding/ft_libc.c`, `ft_math.c`,
`ft_console.c`, `start.S`) is original Silver Lantern code; no third-party source is
vendored. The ARM image links the toolchain's `libgcc.a` under the GCC Runtime Library
Exception, and no host libc/libm is redistributed.

## Not redistributed
Canon EOS 30D/20D/20Da firmware updates and their decrypted images. These stay on the
operator's machine. The operator must obtain firmware from Canon or their own camera.
