# packaging/

The 6.18 image package is built with `make bindeb-pkg` from the repository
defconfig and patch series.  `package-with-desktop-guide.sh` adds the PDF
guide, the desktop autostart entry, the UART console settings
(`gxde-charlotte-serial.cfg`) and the QHW-100 board workarounds
(`gxde-charlotte-board.cfg`) to the image package.

See the [GXDE OS APT packaging and release plan (Chinese)](../docs/gxde_kernel_packaging_zh.md)
for the optional 9000C mainline kernel.

## Vendor reference kernel

A vendor 5.10 desktop kernel package was used privately as a reference during
the PCIe/amdgpu work.  It is **not** redistributed in this repository and its
filenames, configuration or contents are deliberately not recorded here; no
vendor kernel binary (image, modules, headers) is stored in this tree.

What the reference was used for, and what came out of it, is summarised in
`docs/pcie1_ffa_bar_zh.md`: the vendor PCIe stack reaches the secure world
through an FF-A secure partition rather than a platform SMC, and the vendor
`power_misc` driver enables the PMIC rails `pcieSwitch` (LDO16, 2.5 V) and
`pcie2sata` (LDO41, 1.1 V), which the 6.18 kernel currently does not.
