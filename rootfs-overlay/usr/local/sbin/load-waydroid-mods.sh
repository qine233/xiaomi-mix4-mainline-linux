#!/bin/sh
set -e
M=/lib/modules/7.3.10
for m in nf_defrag_ipv4 nf_defrag_ipv6 nf_conntrack nf_nat nft_chain_nat nft_ct nft_nat nft_masq; do
    if grep -q "^$m " /proc/modules; then
        continue
    fi
    if [ -f "$M/$m.ko" ]; then
        /usr/sbin/insmod "$M/$m.ko" || true
    fi
done
