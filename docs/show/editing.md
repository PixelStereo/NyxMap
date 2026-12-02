# Editing snapshots, presets, and sequences

## Include, exclude, or remove

The checkbox in a snapshot's content tree controls **inclusion on recall**. Unchecking a layer, interaction, fixture, or composition keeps its stored contents but leaves that object alone when recalled. It does not delete the stored contents or the live layer.

Select rows in the contents tree and use **Remove elements**, Delete/Backspace, or the context menu to actually remove their stored data. Shift and Ctrl/Cmd allow multiple selection. Selecting a category selects its descendants; selecting a layer removes all its stored contents. Structural source, effect-chain, mask, mesh, routing and animation-list entries represent complete definitions.

Removing contents makes the snapshot **Partial**, indicated in its inspector. Partial snapshots leave unmentioned layers and interactions alone, including objects created later. Ordinary, unedited full snapshots retain their existing full-scene behavior. Removed properties do not reset to defaults. A parameter-only fragment cannot recreate a missing source; include its source definition when recreation is required.

**Update** on a partial snapshot updates only the owners, values and definitions it still holds. Removed items do not reappear. The preset's Update follows the same existing-values rule. Stored edits leave the live composition untouched until a recall.

## Duplicate, copy, and paste

Use **Duplicate** in a snapshot/preset's menu or its duplicate button; Ctrl/Cmd+D also works in the library. Copies receive new identities, so existing sequence targets continue to point to their original objects. Snapshot copies stay beside their original in its group. These operations can be undone/redone.

In the snapshot/preset **contents** tree:

- Select one or more elements, or a whole layer/category.
- Use the Copy, Cut, Paste buttons, context menu, or Ctrl/Cmd+C/X/V.
- Select the destination snapshot or preset and paste. Existing matching elements are replaced; unrelated stored content is retained.
- Per-value delay, transition time and easing travel with the copied value. Paste into an empty snapshot produces a partial snapshot.

The same typed clipboard transfers supported values, structural definitions, animations and interactions between snapshots and presets. It uses the original stable layer/interaction/fixture identities: use it within the same project. It does not clone or retarget live layers. Source/FX/mask definitions remain whole definitions, as in the preset inspector; their existing structural recall rules apply. Layer visibility explicitly copied into a preset is a cut, with an optional delay.

Library Delete removes the entire snapshot/preset. Contents-tree Delete removes only selected stored elements. Copy/paste shortcuts are scoped to their tree/table, leaving text editors' ordinary clipboard behavior available. All new content edits and duplicates support the main undo stack.

## Sequence values and Load as Next

Every project starts with a selected **Sequence 1**. A sequence exposes its **Load as Next** value: set it to the snapshot, preset, timeline or other supported target that should become the next cue. Because it is a show value, it can be driven by an interaction or a timeline, and can be included in presets. Use the value's context menu in the inspector or list to add it to a control workflow.

Fixture and fixture-group values are also first-class show values. In the Layers panel, right-click a fixture or group value (enable, solo, intensity, and fixed channel values where present) to use it in snapshots, presets, timelines, controls or interactions. The same value menu exposes **Fixtures** and **Sequences** at its root, so you can target them without navigating through the composition owner.

## Edit a timecoded sequence

Open **Sequences** and enable **Edit mode · mute TC / AUTO** for the sequence you want to edit.

- Its pending pre-waits and follows are stopped.
- Incoming timecode no longer triggers its cues; the camera/audio/timecode source itself keeps running.
- Manual GO or playing a step auditions one cue immediately, without its pre-wait, tracking, or automatic continuation.
- Disabling Edit mode resumes at the clock's current position. Cues crossed while muted are not replayed; future crossings trigger normally.

The mode is per sequence and saved in the project. Other running sequences remain independent. It is an editing control, not a global pause or a mute of timecode outputs.

## Steps and action groups

The steps table provides multi-selection Copy/Cut/Paste and Delete/Backspace. **Duplicate** or Ctrl/Cmd+D copies the selected steps after the last selected row. Duplicates keep their waits, targets, text and actions, receive fresh identities, and clear their absolute timecodes to avoid two cues firing at the same timestamp. Clipboard paste preserves the stored timecodes, so check them when pasting into the same sequence.

**+ Step** inserts after the current row; Insert and the context menu also offer insertion before/after. Existing step identities follow moves/insertions. Step definition edits support Undo/Redo.

A **group** holds steps that start on one GO and overlap, like a Timeline Group in QLab. Select consecutive steps and press **Group** (or ⌘G, or right-click › **Create Group**): the group takes the first one's pre-wait, timecode and description, the last one's post-wait and what comes next. With nothing selected it makes a new group. In the list a group is a row with a triangle (a click on it, or a double-click on the row, folds it: only what is shown changes, not how it plays), its steps under it, numbered 1.1, 1.2, with a green line down them.

A step of a group is edited like any other: its target (drop a snapshot or a timeline on it; on the group's row, a new step), its description, its **Time** cell. Its pre-wait counts from the group's start, after the group's own pre-wait; those with the same time dispatch in list order during the same cue-clock turn. If they set the same property, the later one wins. AUTO on the group waits for the last of its steps to end, its post-wait included, a timeline played being followed in real time. A group holds up to 64 steps, and no other group.

A group can instead play **one GO per step** (QLab's *Start First And Enter*): choose it with right-click › **Group mode**, or make one with **Create Group, one GO per step**. Its steps stay steps like any other, with their own number, timecode, quantize and **Next**; each GO plays the next one, then the step after the group. The group's row only gathers and folds them, with a blue line down them. Changing the mode of a group keeps its steps and their waits.

Drag rows to move them: between two rows, into a group (on the lower half of its row, or between its steps), or out of it; a green line shows where they will go. ▲ and ▼ do the same one row at a time. A group left with no step goes. **Ungroup** turns a group into consecutive steps with AUTO between them, adding the group's pre-wait to the first and its post-wait and continuation to the last: they then play one after the other. Undo restores it.

## The library's lists

Snapshots, Presets and Timelines share the same bar above their list: **Group**, **+**, **−**, **Update** (snapshots and presets),
**⧉** and **PLAY**. A group is made with **Group**, renamed by a double-click or Return, and filled by dragging rows into it; **−**
on a selected group takes it away and keeps what it holds.

A preset can hold any value: click its name in the inspector in Edit mode (Enable and Solo too), right-click it, or use **Add
elements** above the preset's values, which lists the composition, every layer and the interactions.

The **≡ All** button of the Timelines list folds all the timelines: each one's run on a line, with its time and its transport.
Double-click a line to edit that timeline.

## Keys of the lists

The same keys work in the Snapshots, Presets and Timelines lists and in a sequence's steps, while that list has the focus:

| Key | Does |
| :--- | :--- |
| Return, double-click | Rename the row (edit the cell, in the steps). Neither plays: Return ends what is typed, and a double-click is too near a click to send a look out by accident. |
| ⌘Return / Ctrl+Return | Play the row. |
| Delete, Backspace | Delete the row (undoable). |
| ⌘D / Ctrl+D | Duplicate the row. |
| ⌘G / Ctrl+G | A new group; in the steps, one step of the steps selected. |

A held key does nothing more than one press. Space stays GO and Alt+Space GO BACK everywhere; Shift+Space plays the next step and Alt+Shift+Space the previous one without their timing: at once, nothing following them, and straight to their state (the fade of their snapshot or preset, and every delay, are over); in the steps, double-clicking a step's number plays it.

The field above each library list narrows it to the names holding what is typed (whatever its case and accents) or to a number; Esc empties it.

## A step's times

The **Time** column shows a step's pre-wait (yellow), action (green) and post-wait (blue, counted only with AUTO) on one bar, each with its share of the step's time; a part's number shows when it fits. The whole time is at the end, or the time gone by while the step plays. The tooltip tells all three. Double-click the cell (or Return on it) to change the waits: Return or a click away keeps them, Esc does not. The bar of each step is at its own scale: compare steps by the whole time, not by the length of their bars.

## How a step times its snapshot or preset

A snapshot or a preset stores its values and a default timing: a fade, and the time, delay and curve each value was given. The same snapshot can be a slow build at one step and a hit at another: **each step says how long it takes**, without duplicating the snapshot. The **Fade** column shows the step's fade, its mode when it is not Follow (or the name of its profile), and when the last value gets there if that is later: `Scale  8 s ↦ 10`. The step lasts until then, which is what AUTO waits for.

The **timing inspector** sits on the right of the bottom workspace in every tab. It shows the step the list is on (or the snapshot or preset chosen in the library, read only, with the steps that use it). Its card sets:

- **Mode**. **Follow** keeps what the content stores: values with a time of their own keep it, the others take the step's time (what a step's fade always did). **Scale** stretches every stored time and delay together, so that the longest ends at the step's time: the same look, faster or slower. **Uniform** gives every value the step's time, without delay. A cut (a time of 0) stays a cut in every mode.
- **Time** and **Curve** for the whole step. Left alone, they are the content's.
- **Reset** gives back the content's own timing.

Under the card, **one line per value**, by layer then by category (Source, Region, Color, Spatial, Effects, Compositing, Masks, Animations, Transport): its delay, its time, its curve and a bar on a timeline. Values that share a row (the x and y of a point, the r, g and b of a colour) are set together; a rule that sets only one of them shows them value by value. A dot before each number tells where it comes from: **filled teal** this step's own rule, **ring teal** the rule of its category, **blue** the step's timing (or its profile's), **grey ring** as stored.

Double-click a delay or a time to change it; click a curve to choose one; right-click for **Cut**, **Back to the step's timing** and, on a category, **Same for every layer**. Select several lines for the bar below: **Cut**, **Fan delays 0 → 1.5** (spreads their delays in the order of the lines), **Reset** and the six curves. **Set here only** lists what this step changes. A rule set on a category applies to every value of it in that layer; the nearest to the value wins: its own rule, its layer's category, the category of every layer, the step's mode, time and curve, then what the content stores.

A value that does not fade (a switch, a choice) is a **moment**: a diamond on the timeline in place of a bar. Choose **Start**, **Middle** or **End** of the step's fade from the menu on its Time cell or from the bar below, and type a delay in its Delay cell for an offset. With nothing set it happens at the start, as before.

If the content changes and a rule no longer matches anything (a value that is gone), a banner says so and **Clean up** removes the rules; they are kept until then, in case the value comes back.

Select **several steps** in the list (Shift- or Command-click): the inspector shows what they share and a dash where they differ, and a mode, time, curve or profile chosen is set on each of them, in one undo step. Their lines are per step, so they give way to a note.

### Timing profiles

A **profile** is a way to time a recall, kept under a name and shared: a mode, a time, a curve and rules for a category on every layer. In the card, the **Profile** menu gives a step a profile, **Custom** (the profile's timing is copied into the step, which stops following it) or **New profile from this step…**. A step that uses a profile says only what it changes; **Back to the profile** drops what it changed. **Edit** opens the profile in the inspector: its mode, time and curve, one line per category for every layer, the steps that use it (click one to go to it), **Rename** and **Delete**. Changing a profile changes every step that has not set the same thing itself. Deleting one leaves the steps that used it on their own timing. Profiles are saved with the project, and every change is one undo step.

Where the window is too narrow for the inspector (under about 1000 pixels), it folds away; drag the handle to bring it back.

## Next: GO or AUTO

A step's **Next** cell (double-click or Return) says how the next step starts: **GO** waits for a GO; **AUTO** goes on once this step's action is over, plus its post-wait, following a timeline's real time (a pause or a speed change moves it, and an endless one holds it). Steps that must overlap go in a group, each with its own waits. A project's old Follow steps are read as AUTO, which no longer overlaps them.
