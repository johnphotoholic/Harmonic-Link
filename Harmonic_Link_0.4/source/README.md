# Harmonic Link 0.4.0
Experimental native MIDI FX for Akai MPC Sample with Melodee, by yourmind music.

## Install and test
1. Save a backup of the old Harmonic_Link.clap elsewhere. Close Melodee.
2. Replace that file in Melodee/Plugins/ on the microSD card with the new Harmonic_Link.clap. Do not install both versions at once; they use the same plugin ID. Restart Melodee.
3. Use a disposable test project. Add Harmonic Link to a melodic chord track and one or more melodic follower tracks. Try placing the Master on the first track.
4. K1: Master or Follow. A little pixel conductor is shown in the Master page when space permits. Only K1 is active in Master mode.
5. Follower: K2 selects Harmony; K3 selects Octave (-2 to +2). Hold SHIFT in Root mode to access the original reference pitch on K2. The encoder and Plus/Minus also select/adjust the available parameters.
6. Play C major then F minor at any timing, including between beats. Let C major overlap the start of F minor. In Root mode with reference C, follower C notes just before the F minor attack should remain C; notes on or after the new attack should become F (in SYNC mode). Try Chord mode with E against each chord; F minor should not use E natural.
7. Turn K2 or K3. The actual harmony mode or signed octave appears under its knob for about 1.5 seconds instead of HARM or OCT, then the normal label returns on redraw. Selecting either control with Plus/Minus also shows its value.

## Harmony modes

* **Root**: the original transposition. Write a follower pattern around the reference note (e.g. C); all notes shift by the shortest signed interval to the inferred chord root. Works well for existing bass patterns with intentional intervals.
* **Chord** (default for new instances): maps each incoming note to the nearest pitch class actually heard in the master chord, preserving its register as closely as possible. It distinguishes C major (C E G) from C minor (C Eb G) and uses inversions without changing the chord tone set. No reference setting is required.
* **Smooth**: a voice-leading-inspired chord tone mapper. It balances the original register, the previous follower pitch, the intended direction/interval of the original melody, and common tones. Best suited to a single melodic line. It is a musical heuristic, not a guarantee of optimal harmony or full polyphonic voice leading.

Octave applies in all three modes. Root identification compares an octave-independent pitch-class mask against a precomputed dictionary of 78 nonempty voicing templates (including aliases and omitted-fifth variants). For unambiguous exact matches, inversions do not alter the root. Ambiguous sets prefer an established interpretation for the same pitches, otherwise use bass and chord priority to break ties. Unknown sets use a bounded subset search and contextual fallback, with an uncertainty indicator. The chord tone modes use the actual played pitch classes rather than forcing a theoretical template. In 0.3, chord detection runs at every exact note-event frame, including releases. It does not quantise to beats or require gaps.

## New in 0.4: extended chords and voicings

* The detector recognizes more major, minor, diminished, augmented, suspended, seventh, sixth, added-note, ninth, eleventh, thirteenth and altered chords. Octave doubling and octave displacement do not alter the pitch-class set.
* Inversions, open, spread, drop 2 and drop 1+2 voicings preserve the detected root whenever the received notes identify it uniquely.
* The master and follower screens show the recognized name, for example C MAJ9. A question mark indicates multiple possible roots or an approximate match. Very long names may be shortened to ROOT plus pitch on the master screen to preserve the conductor.
* The exact pitch set is still passed to Chord and Smooth. The detector does not invent chord tones that were not played.
* Different chord names can describe identical pitches (e.g. C6 and Am7). Without host chord metadata the intended root cannot always be inferred, regardless of voicing. The detector preserves an established ambiguity interpretation through revoicing. Host-generated strums and partial releases can temporarily present an incomplete pitch set.
* There is no added MIDI processing delay. Lookup tables are fixed at compile time; unknown pitch sets use a bounded subset lookup.

## Retained from 0.3: overlapping and offbeat chords

* Three or more distinct pitch classes attacked on the same frame immediately establish the new harmony, even if old chord notes are still held. Older chord tails no longer pollute that new chord.
* A two-pitch attack can use a tied common tone from the preceding chord when the resulting familiar triad is unique and the active pitch set is not already a recognized chord. Ambiguous combinations retain the currently tracked notes; releases then refine the harmony at their actual frames. This is a conservative musical heuristic, not a guarantee of the intended chord in arbitrary polyphony.
* Releasing a sounding chord member changes the harmony at the release frame while other selected notes remain. When the newer chord has ended but earlier held notes remain, those notes become eligible again. When all notes have released, the last chord is latched during the rest, as in 0.2.
* Notes with distinct CLAP note IDs can overlap on the same master key. Hosts using ordinary MIDI without IDs cannot distinguish identical notes perfectly.
* Rolled or staggered chord attacks remain real-time: the plugin cannot anticipate future notes, so an intermediate or ambiguous pitch set may be used until further events arrive.

The follower maps new note attacks; an already sustaining follower note is not automatically repitched or retriggered when the harmony changes. This retains the 0.2 note handling and avoids unwanted attacks.

## Timing diagnostic

Each master processing block publishes a fixed-size, frame-ordered timeline containing the chord before the block and all actual chord changes within it. A follower uses the correct chord for each note's original frame, including a chord change at the exact same frame. There is no added intentional note delay.

* SYNC: the master snapshot matched the follower's playback position and block length. A note at the chord change uses the new chord; a note immediately before it uses the old chord.
* LATEST: the master snapshot and follower block did not match (or transport is stopped). The follower uses the latest complete chord instead. During playback this can indicate track order or differing host timelines. Try the Master in the first track and followers later in track order.
* NO LINK: no fresh readable snapshot.

This architecture cannot know a master event the host has not yet delivered. If Melodee calls a follower before the master for the same block, genuine simultaneous behaviour cannot be guaranteed without host cooperation, anticipation or delay. The desktop harness verifies timing when the master processes first, and confirms a nonblocking fallback when it does not. A hardware test is still required. Loop/seek positions that recur identically and unusual track latency arrangements also need testing. Live input uses the latest chord without the same transport guarantee; held follower notes retain their pitch until released and newly attacked. No pitch changes or retriggers are applied to sustaining notes. Chord and Smooth are intended primarily for melodic lines, not separate polyphonic voice assignment; collisions on one output key can retire earlier notes.

## Validation
Native Linux CLAP harness passed 2,676 unique and 1,392 ambiguous dictionary inversion cases, plus 220 master/follower integration cases for inversions and open, spread, drop 2 and drop 1+2 voicings of ten chord families. The previous regression suite also passed (cross-process communication, overlapping chords, ties, release-only updates, exact frame boundaries, note IDs, all three harmony modes, multiple followers, note termination and temporary knob values). See Test_Results.txt. The preview images were rendered by the actual plug-in screen code.

The ARM64 Linux build was cross-compiled using Zig 0.14.1. Its ELF architecture, exported CLAP entry point, and GLIBC 2.17 target were verified. It has not run on an MPC Sample. Keep the 0.3 backup and restore it if needed.

## Build source
The source directory contains the plugin source, SDK components, CLAP headers, test harness and licenses. Run make test using g++ on native Linux. Cross compile with Zig 0.14.1:
    make arm64 ARM_CXX='zig c++ -target aarch64-linux-gnu.2.17 -mcpu=generic -s'

Music theory reference: Berklee Online, Voice Leading Paradigms for Harmony in Music Composition, https://online.berklee.edu/takenote/voice-leading-paradigms-for-harmony-in-music-composition/ . The Smooth implementation is original and simplified, inspired by the principle of economical motion between pitches.

Sample Plugin SDK: Kerem Kilic (Ellic Studio), MIT, revision aba372e51204c6dc72d1cca164572175d971e9e9. CLAP headers: free-audio CLAP, MIT. See source licenses.
