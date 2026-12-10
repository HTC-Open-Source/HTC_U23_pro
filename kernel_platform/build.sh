#!/bin/bash
BUILD_CONFIG=./msm-kernel/build.config.msm.waipio VARIANT=gki "./build/build.sh" 2>&1 | tee build_kernel_platform.log
if [ "$?" != "0" ];then
   echo "build kernel_platform failed?"
   exit 1
fi

echo "repackaging boot image"
./tools/mkbootimg/mkbootimg --kernel out/msm-waipio-waipio-gki/dist/Image --ramdisk tools/mkbootimg/ramdisk.img --os_version 12 --os_patch_level 2023-03-05  --header_version 4 --output boot.img
./tools/mkbootimg/avbtool add_hash_footer --image ./boot.img --partition_size 0x06000000 --partition_name boot

echo "build completed successfully"
