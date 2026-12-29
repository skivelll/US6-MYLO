# US6:MYLO firmware source 825407e9

Source-only historical release snapshot. Every included project source file is byte-identical to the selected local source manifest. Generated test packages, private test signing-key fixtures, non-source QA screenshots, executable/firmware binaries and local device evidence are deliberately absent. See `.mylo-lineage/BUILD-LINEAGE.json` and `SOURCE-CODE-SHA256SUMS.txt` for exact provenance.

**No independent battery/charging hardware safety validation is asserted. This repository does not authorize flashing or charging.** Firmware branch source and Studio branch source are separate because their shared web/source assets may differ; do not merge blindly. The original complete local sealed handoffs are not published.

For firmware rebuild, use the pinned toolchain and exact SDK source/patch files under `.mylo-lineage/sdk` in an isolated SDK; do not modify a shared toolchain. Generated test vectors must be regenerated from project source. No built firmware or private key is shipped.
