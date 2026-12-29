# Blood

`port/src/raw2_blood.c`, GRAPHICS > BLOOD (`[game] blood`, off: as the game shipped).

The game has a whole blood system left in it, and a developer page "BloodEffect" (built in `sub_0017FDE0`) whose settings
(3A2B94..3A2BB0) nothing reads. Only the code that starts a spray was taken out; the port has its own in that place.

| Address | What |
|---|---|
| 3AAF30, 3AAFB0 | the list of splashes, how many |
| `169570` | a step of all the arena's effects; `170470` a splash's: speed x 0.99, falls 0.1, a stain where a drop gets to 0 |
| `1676F0`, `16EA20` | draws them, as lines along their way |
| `168830`, `169010` | one splash gone, all gone. Only the splash is given back, not its drops: the port makes both in one piece |
| `1878F0`, `187970`, `189180` | a stain (46 a frame), drawn into the stain layer, the layer over the mat. x, z / 31: the mat's half width |
| `BE200` | a hit's harm: ecx who is hit, (who hits, the move, the weapon). The move: [5] 1 a strike, 2 a throw |

- Who bleeds: a hit to the head (a hand or foot near it; a throw: the head at the mat) of 250 or more, by chance: the harder and
  the more worn out, the likelier; a weapon about four times as likely. Then he drips for 20-90 s and opens again easily.
- The game lets drops fall to 0, the floor; the mat is at 11.5. Over the mat the port ends them there.
- The game cleans the mat for each match itself. No blood on the wrestlers: the game has no pictures for it.
- The port's chance is its own, not the game's `rand`: a match goes the same with blood on or off.
- Tests: `RAW2_BLOOD=1` on, and every hit in the log; `RAW2_BLOOD_ALWAYS=1` every hit cuts.
