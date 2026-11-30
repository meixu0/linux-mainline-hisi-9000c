# tools/

On-device helpers used during bring-up. Build them on the board or with an
aarch64 cross toolchain.

## charlotte-diag

Freestanding aarch64 MMIO tool used instead of `/dev/mem` when servicing
registers that must not be touched by a normal process.

```sh
make -C tools charlotte-diag
# or: aarch64-linux-gnu-gcc -static -O2 -o charlotte-diag charlotte-diag.c
sudo ./charlotte-diag dump 0xffb85000 0x100
sudo ./charlotte-diag dump 0xfb21b000 0x400
```

Subcommands: `dump`, `blocks`, `ranges`, `find`, `fill`, `fbbars`, `fbinfo`.

> Always stop before reading an unpowered block. On a cold 6.18 boot the DPU
> window (`0xe8800000`) and the PCIe1 DBI (`0xedc00000`) raise a NoC SError.
