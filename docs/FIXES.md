# Code fixes, before and after

The big ones, in plain words. In the code, red is before and green is after (shortened with `...`).

I helped track down the memory leaks, worked out how to break Speed Slice on purpose, and noticed the broken Miis were the same bug in every
sport. [How it was made](../README.md#how-it-was-made) has the rest.

**Jump to:** [Memory](#memory) · [Crashes and freezes](#crashes-and-freezes) · [Motion](#motion) · [Graphics](#graphics) · [Speed](#speed)

---

## Memory

### The game was leaking 15 MB a minute

So there's a function that clears the command buffer every frame. Sounds fine, right? Except it only gave back the *newest* block of memory and
just forgot about all the others. One evening of Resort and the log had **685,788** lost blocks in it.

Why throw them away? They're done, we need more next frame anyway. So why not just put them all back on the free list first:

```diff
 void frame_begin(uint64_t frame) {
     ...
-    dkCmdBufClear(R.cmd);           // forgets every block but the newest
+    recycle_control_chunks(R.cmd);  // hand them all back first
+    dkCmdBufClear(R.cmd);
 }
```

**Better now:** that leak is gone, in both games.

### Miis with no face

Glasses gone, faces gone, sometimes the whole head. The game draws a Mii, then deletes its memory right away. On a real Wii that's fine, the
graphics chip is already done. On the Switch the drawing was still waiting in line, so it drew whatever landed in that memory next.

Why delete something that's still being used? Just wait a second:

```diff
+void __wrap_func_801C10A0(CpuContext* ctx) {  // EGG::ExpHeap::destroy
+  GX_HLE_WaitDrawn();                         // let the drawing finish
+  __real_func_801C10A0(ctx);                  // now you can delete it
+}
```

**Better now:** Miis have their faces back, in every sport.

### Slice too much and things disappear

In Speed Slice, cut the same thing again and again and pieces start vanishing. Every little piece was uploading the *same* shape data all over
again: 7.4 MB for 0.6 MB of actual data. Once the 8 MB were full, the rest just didn't get drawn.

Why send it 32 times? Send it once, and only add the new bit if a piece needs more.

**Better now:** cut as much as you like, nothing vanishes.

---

## Crashes and freezes

### One lost packet and the game hangs

The system function that reads the Joy-Cons wants 16 reports in a row with no gaps. If one gets lost on the radio, it tries again. And again.
And if the Joy-Con goes quiet after that, it never stops. All while holding a lock the game needs.

Why would you wait for a packet that's never coming? Just read what's there and move on:

```diff
-  const size_t got = hidGetSixAxisSensorStates(r.handle, states, 16);
+  const HidNpadSixAxisSensorLifo* list = sensor::ListOf(r.handle);
+  if (list == nullptr) return;
+  const size_t got = sensor::Newest(*list, states, 16, r.clock.started ? r.clock.last : 0);
```

**Better now:** with 10 % of the packets lost, a PC test went from 161 of 240 frames to all 240.

### Crashing the first time it saves

Version 1.3 passed every PC test, then died on a real Switch at its first save. It used `std::thread::detach()`, which the Switch simply
doesn't have. So we don't detach threads any more.

**Better now:** saving works, and quitting waits until it's done.

### Splashes and sparks crash the game

There was a speed shortcut for effects in there from the *Mario Kart Wii* port. What's that doing in Wii Sports? The two games don't even store
their data the same way. Out it went.

**Better now:** Power Cruising and everything else with splashes, sparks or dust stopped crashing.

### The crash handler was crashing too

Four threads were missing their own storage. If one of them crashed, the crash handler crashed as well, and the report blamed the wrong thing.

**Better now:** `last_error.txt` tells you where it really broke.

---

## Motion

### "Forward" slowly wanders off

Put a Joy-Con down and the Switch says it's turning at exactly 0. Exactly. No real sensor does that, the console is just covering it up. The games
believed it, decided "no drift here", and then it drifted as soon as you played. It did this in all **1,757** still moments in the recordings.

```diff
+  if (zeros * 10 > samples) {  // that's the console's zero, not a real reading
+    ++masked;
+    return;
+  }
   found = mean;
   ready = true;
```

**Better now:** the real drift gets measured, and every Joy-Con's own values are saved for next time.

### Paddles and swords fighting your hand

The game had its own idea of the angle and kept correcting it with a sensor bar. There is no sensor bar! So it kept pulling you back to level.
Why guess when the Joy-Con already knows its angle?

**Better now:** it was off by 14 degrees on average and up to 68. Now it's 0 (measured in the PC build).

### "Down" wasn't down

The recorded Joy-Cons were wrong about which way is down by 9 to 21 degrees, so everything was tilted. The game now works out each Joy-Con's error while you play.

**Better now:** after reconnecting a Joy-Con, tilt went from 14.5 degrees off to 3.

### Your sword spins round in the middle of a cut

Down on the stick resets the sword, and your thumb is *on* the stick. Swing hard, thumb slips, and forward was suddenly 98 degrees off. Down is
now ignored while your hand is turning fast.

**Better now:** hard swings don't reset your aim.

---

## Graphics

### Cars changing colour

Parked cars in Speed Slice kept changing colour and losing their windows. On a Wii, one function only makes a note and writes it down later. The
port wrote it straight away and wiped out what the game had just picked. **0 of 436** were right.

So why not just make a note, like the Wii does?

```diff
 void __GXSetMatrixIndex(GXAttr matIdxAttr) {
-  if (matIdxAttr < GX_VA_TEX4MTXIDX) { ... }  // wrote it straight away
+  sMatIdxNoted[matIdxAttr < GX_VA_TEX4MTXIDX ? 0 : 1] = true;  // just a note
 }
```

**Better now:** 436 of 436.

### The blue corner in Island Flyover

Fly into a tunnel and the top left of the screen goes dark blue. The game was writing *transparency*, the port thought it was *blue*. Same bits,
wrong meaning.

**Better now:** tunnels look like tunnels.

---

## Speed

### Doing the same work every frame

One texture check ran again every single frame, even when nothing could have changed. That was 4 % of the game's main thread in Resort's menus. Why check
something that didn't change? Skip it.

The slowest parts of Swordplay Showdown were also rewritten as native code and checked against the original.

**Better now:** Showdown needs about 20 % less work (measured on a PC), and version 2.4 runs well at stock clocks.

### Music falling behind

Sound was waiting for the picture, so a slow frame meant slow music. Why should it wait? It has its own thread now.

**Better now:** a slow frame doesn't hold up the sound.

---

Every version is in the [changelog](../CHANGELOG.md).
