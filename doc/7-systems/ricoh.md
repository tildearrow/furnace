# Ricoh RF5C68

YM2612's sidekick - poor man's SNES DSP. 8-channel PCM sample-based synthesizer used in Sega CD, Fujitsu FM Towns and some of Sega's arcade machines. supports up to 64KB of sample data.

Furnace implements a basic on-the-fly sample loading system. four effects control its operation.

## effects

- `28xx`: **set sample load address (lower byte).**
  - the address is a 16-bit offset which determines where a sample will be loaded at.
- `29xx`: **set sample load address (upper byte).**
- `2Axx`: **load sample.**
  - `xx` is the sample index.
  - sample loading begins as soon as this effect is used.
  - the sample is copied to the chip's memory at a speed which may be set in chip config (by default 1024 bytes/tick).
  - any samples that were present in the loading area will be overwritten and become corrupted!
  - starting another sample load process while a sample is already being transferred will result in the previous sample load process being halted.
- `2Bxx`: **set upper byte of sample index.**
  - used to load samples with index greater than 255.
  - call before using `2Axx`!

## info

this chip uses the [RF5C68](../4-instrument/rf5c68.md) instrument editor.

## chip config

the following options are available in the Chip Manager window:

- **Clock rate**: sets the rate at which the chip will run.
- **Chip type**: changes the chip model.
- **Sample load speed**: sets the transfer speed for on-the-fly sample loading, in bytes per tick.
