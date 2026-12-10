# Processor references

- [ADSP-BF531/BF532/BF533 data sheet](https://www.analog.com/media/en/technical-documentation/data-sheets/adsp-bf531_bf532_bf533.pdf)
- [ADSP-BF533 hardware reference, Rev. 3.6](https://www.analog.com/media/en/dsp-documentation/processor-manuals/ADSP-BF533_hwr_rev3.6.pdf), including the BF531 and BF532
- [Blackfin programming reference, Rev. 2.2](https://www.analog.com/media/en/dsp-documentation/processor-manuals/Blackfin_pgr_rev2.2.pdf)
- [BF531/BF532/BF533 silicon anomaly list](https://www.analog.com/media/en/dsp-documentation/integrated-circuit-anomalies/ADSP-BF531_BF532_BF533_anomaly.pdf)
- [GNU Binutils 2.42 source](https://ftp.gnu.org/gnu/binutils/binutils-2.42.tar.xz), configured with `--target=bfin-elf` for the assembler oracle

With GNU Blackfin tools, regenerate the test encoding evidence from the authored
assembly. The decoder and CTest do not depend on the assembler or manuals.

```sh
mkdir -p build/local
bfin-elf-as -mcpu=bf531 test/isa/encodings.s -o build/local/encodings.o
bfin-elf-objdump -d build/local/encodings.o
```
