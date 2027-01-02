# nb_sonicpi

Sonic Pi's synths as [nb](https://github.com/sixolet/nb) voices: any norns script that embeds nb
(its voice selector params) can play them, whatever engine the script runs.

- four voices, `sonicpi 1` .. `sonicpi 4`, each with its own params (PARAMETERS > `sonicpi N`,
  shown while a script's nb selector uses the voice):
  - `synth`: one of Sonic Pi's gated synths (44: beep, saw, prophet, tb303, supersaw, hollow,
    piano, rhodey, kalimba, the noises, ...), so notes are held from note on to note off
  - `amp` (nb's velocity scales it), `pan`
  - `cutoff` (MIDI note) and `res`: only for the synths that have them (the others hide them);
    choosing a synth sets them to its own defaults
  - `attack`, `decay`, `sustain level`, `release` (seconds)
- one FX for the voices of a norns (PARAMETERS > `sonicpi fx`): none, reverb, echo, distortion,
  lpf, tremolo, slicer, bitcrusher, krush, ixi_techno, with its `mix`
- nb's pitch bend (per note), slew (Sonic Pi's `slide` on the note's controls) and modulate (opens
  the cutoff by up to 40 notes)

The sound goes as Engine_SonicPi's does: through Sonic Pi's run mixer (basic_mixer at 0.3) and
main mixer into this norns' outputs. With several norns on one SuperCollider server (norns-ease,
linux/README.md "Several norns"), each norns' voices play into that norns' own outputs: the Lua
side sends to its norns' sclang port (57120 + 10 * NORNS_INSTANCE), and the SC side
(lib/nb_sonicpi.sc) makes one SonicPiPlayer per norns in that norns' audio context (its og group,
its out_b). It goes when the script ends (after its cleanup) or when the norns does.

## Needs

- the Sonic Pi assets: the package `norns-sonicpi-assets` (and `norns-sonicpi-assets-sc808` for the
  SC-808 drums, which the voices don't use), in /usr/share/norns/sonicpi, or `NORNS_SONICPI`
- sc/engines/Engine_SonicPi.sc (SonicPiDefs, SonicPiPlayer), part of norns-ease
- turn it on in SYSTEM > MODS (or `NORNS_MODS=nb_sonicpi`), then restart norns

## Licences

lib/mod.lua and lib/nb_sonicpi.sc: GPL-3.0-or-later. The SynthDefs, samples and buffers they play
are Sonic Pi's, under their own licences (Sonic Pi's LICENSE.md: MIT, GPL-3, EPL-2.0 or GPL-2.0+
with Classpath exception; samples CC0; sc808 "permission for free use").
