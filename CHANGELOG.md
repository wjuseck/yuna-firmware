# Yuna firmware changes

## 1.0.0 (Dec 19 2026), first shipping release
- Same code as 0.9.6, released after the 1.0 tests passed on two units: card updates (install, already current,
  crash rollback, USB-C install from either bank, power cut during an update), the two-module band bus, V/OCT
  tuning (within 1 cent per octave on both units) and a 12-hour PERF soak with no restarts and no new audio dropouts.

## 0.9.6 (Dec 18 2026), release candidate for 1.0
- Built with the production update key (BD59F8EA). From this version, card and USB-drive updates must be signed by
  Living Music Machines. Installing over USB-C (DFU) stays open to anyone.
- On USB power alone (no rack power) her face shows "No rack power / USB: updates only": the knobs, CV and OUT need
  the rack's +-12 V.
- The USB drive screen says how to give her card back ("Eject the drive to give her card back").
- Band bus fixed: the data-phase bit timing was out of the chip's range (TSEG1 39, limit 32), so every frame failed
  its own bit check and the controller went bus-off, with or without a cable. Now 2 Mbit/s data (prescaler 2,
  1+19+5 tq), with compile-time range checks on every timing value. First two-module bus test passed Dec 18.
- Serial `i` also prints the bus controller's last error (arbitration and data phase).
- V/OCT scale corrected to the rev 4.x hardware: 10.0 octaves across the ADC (was 11.5, which would need RV5 at the
  very end of its travel). Untrimmed units now land within a few cents per octave; RV5 trims each one exactly
  (clockwise widens the octaves, about 12 to 16 cents per octave per turn).
- Code reorganised for the open-source release: the application is split by job (see `src/app.h`), version-history
  comments moved here. Behaviour unchanged otherwise.

## 0.9.5 (Dec 15 2026)
- PERF: each gate flashes the screen magenta (side glow plus a light wash, 260 ms).
- PERF: dance speed follows CLOCK more strongly: (tempo / 120 BPM) squared, 0.60x to 1.50x.

## 0.9.4 (Dec 13 2026)
- Line files can't shift subtitles: line numbers are fixed by file, and a LINE file copied in many pieces still loads
  (768 pieces allowed).
- A bad line file shows a yellow notice on screen for 15 s after the card is read.

## 0.9.3 (Dec 13 2026)
- PERF follows CLOCK: dance speed follows the tempo, and cuts between dance segments land on beats.
- PERF shows GATE: a magenta flash on each new gate.

## 0.9.0 (Dec 5 2026)
- Firmware updates from the card (YUNA.UPD, signed), with automatic rollback if a new version fails to start.
- USB drive mode: with USB-C on a computer, her card appears as a disk.
- The band bus: modules on the side ports find each other and never talk over each other; line packs that play only
  when given band mates are present.

## 0.8.x (Nov 2026)
- Screen modes: Yuna, Yuna + subtitles, settings display, scope, off (hold SHH at power-on).
- Glide (hold SHH, turn PITCH) and vibrato (hold SHH, turn VOICE), saved.
- Articulation and syllables on GATE and CLOCK; the 16-voice bank; harmony chords (Plaits chord set).
- Startle on a knock, the sleep ladder (yawn 30 min, drowsy 35, asleep 40), glances when a cable goes in.

## 0.7.x and earlier (Oct 2026)
- The face from clips on the card, spoken lines with their sound, CHAT / PERF / SHH.
