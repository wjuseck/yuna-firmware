# Third-party software in Yuna's firmware

Yuna's own code is under the MIT license (see `LICENSE`). The firmware is also built from the projects below.
Their full license texts are in each project's folder under `ext/` (fetched by `fetch_ext.sh`) or in the file header.

| Project | Used for | License |
|---|---|---|
| [DaisySP](https://github.com/electro-smith/DaisySP) by Electrosmith (`ext/daisysp/Source` only; the `DaisySP-LGPL` folder is not used) | sound building blocks | MIT |
| [TinyUSB](https://github.com/hathach/tinyusb) by Ha Thach | USB serial and USB drive mode | MIT |
| [Monocypher](https://monocypher.org) by Loup Vaillant (`src/monocypher*.c/h`) | checking the signature on firmware updates | BSD-2-Clause or CC0-1.0 (your choice) |
| STM32H7 HAL driver by STMicroelectronics (`ext/hal`) | chip peripherals | BSD-3-Clause |
| CMSIS Core and CMSIS device files for STM32H7 by Arm and STMicroelectronics (`ext/cmsis_core`, `ext/cmsis_dev`) | chip startup and registers | Apache-2.0 |
| DejaVu Sans Mono Bold (rendered into `src/font8x16.c` and `src/fontaa.c`) | on-screen text | Bitstream Vera / DejaVu font license (free, notice required) |
| newlib-nano (linked by the Arm GNU toolchain) | C library | BSD-style licenses (see the toolchain's newlib notices) |

## Notices

**Bitstream Vera / DejaVu fonts.** Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera is a
trademark of Bitstream, Inc. DejaVu changes are in the public domain. The bitmap fonts in this firmware are rendered
from DejaVu Sans Mono Bold and are distributed under the same terms.

**STMicroelectronics HAL.** Copyright (c) 2017 STMicroelectronics. Redistribution and use in source and binary forms,
with or without modification, are permitted under the BSD-3-Clause conditions in `ext/hal/LICENSE.md`.

**Arm CMSIS.** Licensed under the Apache License, Version 2.0 (`ext/cmsis_core/LICENSE.md`).

**DaisySP.** Copyright (c) 2020 Electrosmith, Corp. MIT license (`ext/daisysp/LICENSE`).

**TinyUSB.** Copyright (c) 2012-2026 Ha Thach (tinyusb.org). MIT license (`ext/tinyusb/LICENSE`).

**Monocypher.** Copyright (c) 2017-2020 Loup Vaillant and contributors. BSD-2-Clause or CC0-1.0 (header of `src/monocypher.c`).
