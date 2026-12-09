# Timecode and time

Where a timecode comes from, where it goes, and how it moves a media, a sequence or a preset.

## The clock: a Timecode generator

A timecode in NyxMap is a **Timecode generator**: drop **Timecode** from the Media Bin (Generators) on a layer. Its **Source** tab says where the time comes from:

| Source | The clock |
|---|---|
| Internal › Time of day | The time of the machine. |
| Internal › Free run | Its own transport: play, pause, rewind, a position, in and out points, a play mode. |
| LTC, MTC | Read from an audio input, or from a MIDI input. |
| ATC | Read from the pictures of an NDI source or a DeckLink input. |

**Rate** and **Offset (frames)** apply to all of them. The layer shows the time; its value is also available as **Timecode › Time (s)** (`tc/time`): the seconds since 00:00:00:00, whatever the source, the offset included. (**Position** is the free run's transport only.)

## Sending it: the Timecode page of the Device Manager

A generator sends its time to one **timecode output** (the **Output** of its Source tab). Where that output goes is patched on the **Timecode** page of the Device Manager (**Window › Device Manager**): **MTC** on one or more MIDI ports, **LTC** on a channel of one or more audio outputs. The page also says which layer drives each output, and an output that a layer drives cannot be removed from there. The pictures of an NDI or DeckLink viewport carry the timecode of the output chosen in the viewport's own settings (ATC).

## Starting presets, snapshots and timelines with a timecode

In the **Sequences** window, choose the sequence's clock with the **Timecode:** button: a media's **Playhead**, a Timecode generator's **Time** (any source: LTC, MTC, time of day, free run) or its free run's **Position**. A step with a timecode gets its **GO** when the clock reaches it, and a step can recall a preset or a snapshot, or play a timeline. After a jump of the clock, the last step before it plays. **Edit mode** mutes the clock while you work.

## A media that follows a timecode

On a video or audio layer, **Source › Timecode** takes a Timecode generator and a **Start**: the media is at its first frame when the clock reads Start, runs on with it, and holds its first or last frame outside. Under it there is an ordinary interaction (named *Follow Timecode*) from the clock's **Time** to the layer's **Source › Time**, editable in the interactions list.

The media is not forced onto the clock at every frame. While the clock moves as the media plays (within two frames, 50 ms at least), the media runs by itself, sound included, and is put right only if it drifts. A jump of the clock moves it once. If the clock stops, the media holds still where it is.

## Animating where a media plays

**Source › Time (s)** (`time`, OSC `/layer/<name>/source/time`) is the value that says where the media is. Drive it like any other number: a layer animation (a random wave, an oscillator, keys), a timeline track or an interaction. It is a value, unlike **Seek To** which stays an action that a timeline fires as a flag.

* A target that moves as the media plays leaves it running; a target that stands still, goes another way or another speed is a **scrub**: the media goes to it at every frame and its sound is held.
* Once nothing is aimed at it any more (the animation removed or switched off), the media plays on from where it is, on its own clock.
* It is not saved and not held by snapshots and presets: it is a state of the show, not of a cue.

Scrubbing back and forth asks the decoder for a new frame at every step. It is smooth on intra-frame codecs (ProRes, HAP, image sequences) and depends on the machine on long-GOP H.264 or H.265: this was not measured, so test a clip before a show.

## What is not there

* A media does not *send* a timecode: LTC and MTC come from a Timecode generator. To send the time of a media, follow it with a free-run generator's position.
* There is no DMX or NDI timecode input other than the generator's own sources.
