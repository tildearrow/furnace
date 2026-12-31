# 32X PWM

the Sega 32X has its own audio output, using 1-bit PWM at a high clock rate to output PCM samples.

Furnace implements two modes: mono and stereo with hard-panned channels. there's no volume or panning control.

## effects

nope

## info

this chip uses the [Generic Sample](../4-instrument/sample.md) instrument editor.

## chip config

the following options are available in the Chip Manager window:

- **Output resolution**: sets the length of a PWM cycle. this controls the trade-off between output sample rate and bit depth/sample resolution.
  - lower values sacrifice depth for a higher sample rate.
  - higher values do the opposite.
  - beware! a value too high may result in the PWM hiss becoming audible, which may damage your ears.
  - ideal values for specific bit depths include:
    - 255: 8-bit
    - 511: 9-bit
    - 1023: 10-bit
- **Channels**: sets the number of channels.
  - if set to 1, it operates in mono mode. a single channel.
  - if set to 2, it operates in stereo mode, with channel 1 panned left and channel 2 panned right.
