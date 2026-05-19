# PrivDedup

PrivDedup is a research prototype for **fully outsourced
privacy-preserving multi-party deduplication**. Multiple data providers encode
their local datasets into masked IBLT tables and send them to an untrusted cloud
server. The cloud aggregates the tables, the pairwise masks cancel, and the
cloud peels the aggregate IBLT to recover the exact deduplicated union.

This repository contains the core experiment source code for the paper
**"PrivDedup: Fully Outsourced Privacy-Preserving Multi-Party Deduplication"**.
Generated logs, result tables, figures, and figure-generation utilities are intentionally
not included.

## Layout

- `src/`: C++17 implementation of the protocol, socket transport, dataset
  generation, key exchange, and CLI entry point.
- `third_party/`: vendored external code. The current prototype uses the
  official BLAKE3 C implementation.
- `CMakeLists.txt`, `build_linux.sh`: Linux build configuration.

## Build

```bash
./build_linux.sh
```

The executable is generated at:

```bash
./build/priv_dedup
```

Equivalent manual build:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j "$(nproc)"
```

## Quick Run

Start the cloud:

```bash
./build/priv_dedup -role cloud -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
```

Start three providers in separate terminals:

```bash
./build/priv_dedup -role provider -r 0 -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
./build/priv_dedup -role provider -r 1 -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
./build/priv_dedup -role provider -r 2 -k 3 -nn 10 -bits 64 -alpha 1.3 -port 12345
```

Useful parameters:

- `-k`: number of providers.
- `-n` or `-nn`: per-provider dataset size; `-nn 10` means `2^10` records.
- `-d`: IBLT hash degree. The paper default is `3`.
- `-alpha`: primary IBLT expansion factor. The paper default is `1.3`.
- `-overlap`: overlap ratio used by the synthetic data generator.
- `-net`: application-level network profile, such as `local`, `lan`, `wan50`,
  or `wan100`.

Each process prints protocol time, communication bytes, IBLT sizes, decoding
status, and server-side timing counters.

## Notes

This code is an experimental prototype, not a production cryptographic library.
It uses fixed 64-bit synthetic identifiers for evaluation, field arithmetic over
`q = 2^64 - 59`, BLAKE3-based PRFs, pairwise X25519-derived bucket masks, and a
deterministic reversible prototype encryption layer for benchmarking.

The implementation is meant to exercise the paper's system costs: provider-side
encoding and masking, provider-to-cloud upload, server aggregation,
peeling-based decoding, optional second-round recovery, and communication
accounting.
