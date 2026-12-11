# Atari Lynx/MIKEY

the Atari Lynx is a 16 bit handheld console developed by Atari Corporation, and initially released in September of 1989, with the worldwide release being in 1990.

while it was an incredible handheld for the time (and a lot more powerful than Game Boy), it unfortunately meant nothing in the end due to Lynx being a market failure, and ending up as one of the things that contributed to the downfall of Atari.

although the Lynx is still getting (rather impressive) homebrew developed for it, that does not mean the Lynx is a popular system at all.

but hey, Furnace supports it, so...

the Atari Lynx has a 6502-based CPU with a sound part (this chip is known as MIKEY). it has the following sound capabilities:
- 4 channels of LFSR-based sound, which can be modulated with different frequencies (×0, ×1, ×2, ×3, ×4, ×5, ×7, ×10, and ×11) to create square waves and wavetable-like results.
  - likewise, when a lot of the modulators are activated, this can provide a "pseudo-white noise"-like effect, which can be useful for drums and sound effects.
- soft stereo panning capabilities via the `08xx` effect command.
- four 8-bit DACs (Digital to Analog Converter), one for each voice. this allows for sample playback (at the cost of CPU time and memory).
- a variety of pitches to choose from, and they go from 32Hz to "above the range of human hearing", according to Atari.

## effects

- `3xxx`: **load LFSR.** this is a bitmask with values ranging from `000` to `FFF`.
  - for it to work, duty macro in instrument editor must be set to some value. without it LFSR will not be fed with any bits.

## info

this chip uses the [Atari Lynx](../4-instrument/lynx.md) instrument editor.

## chip config

the following options are available in the Chip Manager window:

- **Consistent frequency across all duties**: uses an algorithm to calculate frequency depending on duty.
  - make sure you reset phase on each note. otherwise sudden changes in the LFSR may make this option less effective.

## ROM export

songs using this chip can be exported with **File > Export > ROM** as ca65 assembly that a small player on real hardware feeds into Mikey. every subsong is played back in Furnace and the register writes are recorded, then organized into tables:

- **song table**: points to the order list of each subsong.
- **order list**: one pattern per music channel per entry. it ends with a loop back to the song's loop point, or with an end marker.
- **patterns**: one sequence per row.
- **sequences**: what one channel does during one row (register writes and waits).

identical sequences and patterns are stored only once, and since register numbers in sequences are relative to the channel, the channels share them too.

options:

- **assembly with player (ca65/cc65)**: a `.s` file containing the data and a 65SC02 player. assemble it with ca65 and link it into your cc65 project.
- **assembly, data only**: the same data without the player. the tables are exported for use by your own player.
- **base label name**: prefix for the player's symbols (default `lynxmus`).
- **Tick Rate**: how many times per second the player is called. 0 uses the song's tick rate.
- **loop**: jump back to the song's loop point at the end. otherwise the song silences the music channels and stops.
- **export all subsongs**: export every subsong (song number = subsong number). otherwise only the current one is exported.
- **music channels**: the channels the music uses. channels left out are not exported and the player never touches them, so a game can use them for sound effects. write the music in the channels you keep; if a left out channel plays sound, the export warns about it.
- **chip to export**: which Lynx chip is used if the song has more than one.

from the command line: `furnace -romout song.s song.fur`, with options passed as `-romconf key=value` (`format` 0/1, `baseLabel`, `tickRate`, `loop`, `allSubSongs`, `channels` (bit mask: 1 = channel 1, 2 = channel 2, 4 = channel 3, 8 = channel 4), `sysToExport`).

using it from C (with the default label):

```c
void lynxmus_init(void);
void __fastcall__ lynxmus_play(unsigned char song);
void lynxmus_update(void);   /* call once per tick */
void lynxmus_stop(void);
unsigned char lynxmus_playing(void);
extern unsigned char lynxmus_pan, lynxmus_stereo;

lynxmus_init();
lynxmus_play(0);
/* then call lynxmus_update() from your frame loop, VBL handler or a timer interrupt */
```

the player uses 4 bytes of zero page (`ZEROPAGE` segment) and at most 32 bytes of `BSS`, and puts the data in `RODATA`. it clobbers A, X and Y.

### sound effects

$FD44 (attenuation enable) and $FD50 (stereo disable) hold bits for all four channels. the player keeps copies of them in `lynxmus_pan` and `lynxmus_stereo`, and only changes the bits of the music channels. `lynxmus_init()` sets them to `$FF` and `$00`. sound effect code that changes these registers should do it through the copies:

```c
lynxmus_pan = (lynxmus_pan & 0x77) | 0x88;  /* channel 4: attenuation on */
*(unsigned char*)0xFD44 = lynxmus_pan;
```

### data format

- `SONG_TABLE_START_LO`/`_HI`: address of each song's order list.
- order list: entries of `NUM_CHANNELS` pattern numbers, then `$FF lo hi` (continue at the order list start + `hi:lo`) or `$FE` (end of song).
- `PAT_TABLE_START_LO`/`_HI`: address of each pattern. a pattern is one sequence number per row, ending with `$FF`.
- `SEQ_TABLE_START_LO`/`_HI`: address of each sequence.

if a song has more than 255 different sequences, patterns hold 2-byte sequence addresses instead (ending with `.word 0`), there is no sequence table, and `SEQ_WIDE` is set to 1. the exported player handles both.

a sequence is a list of commands:

| bytes | meaning |
|-------|---------|
| `00-0A vv` | write `vv` to a register. `0-7`: `$FD20+ch*8+n` (volume, feedback, output, LFSR, backup, control, counter, other). `8`: `$FD40+ch` (attenuation). `9`: `$FD44`. `A`: `$FD50` (only the bits of the music channels are set) |
| `80-FC` | end of tick, then stay idle for `byte-$80` more ticks |
| `FF` | end of sequence |

all sequences of a row last the same number of ticks. when they all end, the player moves to the next row on the same tick.

limitations:

- PCM sample playback is not exported.
- the data is exported at a fixed rate; the player must be called at that rate or the song will play faster/slower.
- at most 254 different patterns.

