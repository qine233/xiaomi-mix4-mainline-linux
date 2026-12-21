#!/bin/sh
set -e
M=/lib/modules/7.3.10
for m in videobuf2-common videobuf2-memops videobuf2-v4l2 videobuf2-dma-contig v4l2-mem2mem qcom-iris; do
    key=$(echo "$m" | tr '-' '_')
    if grep -q "^$key " /proc/modules; then
        continue
    fi
    /usr/sbin/insmod "$M/$m.ko"
done
