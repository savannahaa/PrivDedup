# PrivDedup Project Guide

This file gives a short reading order for the source code.

## Protocol Idea

Each provider locally builds a masked IBLT for its dataset. The cloud sums all
submitted tables, pairwise masks cancel in the aggregate, and singleton peeling
recovers one copy of every distinct record. If the primary table leaves a
residual core, the protocol can request an auxiliary IBLT for core-involved
items.

Main notation used by the code and paper:

- `n`: number of providers, CLI `-k`.
- `m`: per-provider dataset size, CLI `-n` or `-nn`.
- `N`: distinct union size.
- `d`: number of IBLT hash functions.
- `M1`: primary IBLT size.
- `M2`: auxiliary IBLT size when round 2 is used.

## Reading Order

1. `src/dataset.*`: synthetic input generation and overlap control.
2. `src/field.h` and `src/bucket.*`: field arithmetic and IBLT bucket format.
3. `src/dedup_protocol.*`: primary encoding, masking, aggregation peeling, and
   auxiliary recovery.
4. `src/key_exchange.*`: provider-pair X25519 setup for canceling masks.
5. `src/network.*`: socket messages, table transmission, network profiles, and
   byte accounting.
6. `src/main.cpp`: CLI parsing and cloud/provider execution flow.

## Smoke Test

Build first:

```bash
./build_linux.sh
```

Run one cloud and three providers:

```bash
./build/priv_dedup -role cloud -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
./build/priv_dedup -role provider -r 0 -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
./build/priv_dedup -role provider -r 1 -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
./build/priv_dedup -role provider -r 2 -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
```

A successful run reports `Success` and prints timing plus communication
counters. Generated build and experiment outputs should remain outside the
source release.
