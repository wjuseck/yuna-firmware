#!/bin/bash
# Fetch the third-party sources the Makefile expects in ../ext, pinned to the commits Yuna's firmware was built with.
set -e; mkdir -p ../ext && cd ../ext
get() { [ -d "$1" ] || { git clone "$2" "$1" && git -C "$1" checkout -q "$3"; }; }
get hal        https://github.com/STMicroelectronics/stm32h7xx_hal_driver.git 7e541d9
get cmsis_dev  https://github.com/STMicroelectronics/cmsis_device_h7.git      81db1ec
get cmsis_core https://github.com/STMicroelectronics/cmsis-core.git           01d1814
get tinyusb    https://github.com/hathach/tinyusb.git                         f652ab9
get daisysp    https://github.com/electro-smith/DaisySP.git                   a0494a3
echo "ok - now: make"
