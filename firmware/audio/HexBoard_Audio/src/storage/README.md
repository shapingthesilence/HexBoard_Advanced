# Sampler SDIO transport

Local fork of Arduino-Pico 6.2.0 bundled SdFat `SdCard/PioSdio/PioSdioCard`.
Original MIT notices are retained in each source. The manifest pins the original
inputs. We rename the class and add bounded asynchronous CMD18/CMD12 and eight
sector PIO/DMA reads, completion through the existing audio DMA IRQ dispatcher, stopped-service I2S refill, and clean
PIO/DMA teardown. Installed Arduino dependencies are never modified.

All audio-processor SD access shares this native 4-bit driver and one FsVolume;
SPI/native modes are never mixed. The SD clock is explicitly limited to 25 MHz.
A whole PIO block is claimed; RP2350 has three blocks. DMA completion does not
parse FAT, allocate, wait for the card, validate PCM, or modify the page cache.
