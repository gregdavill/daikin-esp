# P1/P2 packets seen by the controller

What the Daikin P1/P2 bus carries on one ducted system, and what the
`daikin_ducted` component does with each packet. Written from bus captures;
anything not seen in a capture is marked as coming from elsewhere.

- Outdoor unit: `RZQ100LV1` (from packets 0x35 and 0xA1).
- Indoor unit name as sent in 0x36: `5U7/112`.
- Wall controller is the bus main controller; this board is the auxiliary
  controller at address `F0`.

Sources, as named in the tables:

- **capture**: seen in `docs/captures/`. Summarise one with
  `tools/p1p2log.py summary FILE`, compare two with `tools/p1p2log.py diff`.
- **P1P2MQTT**: Arnold-n/P1P2MQTT,
  `doc/LogicalFormat/Daikin-protocol-FDY125LV1.md`. A different model
  (FDY125LV1), reverse engineered, close but not identical to this unit.
- **guess**: inferred, not confirmed.

## Captures

| File | State | Packets |
|---|---|---|
| `captures/20261215-off.log` | Unit off, 300 s, about 27 C indoors | 3141 |
| `captures/20261215-cool-running.log` | Cool, setpoint 25, fan medium, compressor running | 1955 |
| `captures/20261215-wall-fan-speeds.log` | Wall controller: fan low, high, medium | 1578 |
| `captures/20261215-wall-setpoint-compressor-cycle.log` | Wall controller: setpoint 25, 23, 25. The compressor stops at 23:09:30 and restarts at 23:13:35 by itself | 5207 |
| `captures/20261215-wall-fan-only.log` | Wall controller: cool to fan only | 3047 |
| `captures/20261215-wall-dry.log` | Wall controller: fan only to dry | 2418 |
| `captures/20261215-wall-auto.log` | Wall controller: dry to "auto" (the bus shows cool) | 1895 |
| `captures/20261215-wall-power-cycle.log` | Wall controller: off, on | 1256 |
| `captures/20261215-ha-off-cool-setpoint-fan.log` | Home Assistant: off, cool, setpoint 24, fan low, setpoint 25, fan medium. Includes the API command lines | 3184 |
| `captures/20261215-ha-auto-from-cool.log` | Wall controller: auto to cool (23:42:52). Home Assistant: heat/cool (23:43:31) | 2278 |
| `captures/20261216-bus-rejoin.log` | The controller rebooting with the unit running (DEBUG log, first sight of each packet) | 43 lines |

No capture has a CRC error. Heat has not been captured; its values are from
P1P2MQTT.

To take a capture, set `logger: level: VERY_VERBOSE` so every packet is
logged. At the default DEBUG level the component logs a packet only when its
bytes change, in the same `pkt=[...]` form, so the tool reads those logs too
(the counts then mean changes, not packets).

```
esphome logs esp-daikin-ctrl.yaml --device ADDRESS > raw.log
tools/p1p2log.py strip raw.log > docs/captures/DATE-STATE.log
```

`strip` keeps only the bus lines, so device names and addresses stay out of
the repo.

## Framing

```
direction  address  type  payload (0 to 20 bytes)  crc
```

- direction: `00` request from the main controller, `40` reply, `80` seen on
  two packets that get no reply (0x18 and `80 80 00`).
- address: `00` the indoor unit, `F0` the auxiliary controller, `01` to `10`
  in the 0x20 scan.
- crc: one byte over everything before it, table in `daikin_ducted.cpp`
  (reflected polynomial 0xD9, initial value 0).

Byte numbers in the tables count from the first payload byte, the byte after
the type. The code's `buffer[]` offsets are three higher; its `payload[]`
offsets are the same as the tables.

Temperatures marked f8.8 are a whole-degree byte followed by a 1/256 byte.

## Cycle

From the log timestamps (taken when the line was logged, so good to perhaps
20 ms), the main controller repeats roughly this every 3.5 s:

```
00 NN 20   scan, NN steps 00..10, one address per slot
00 f0 38   control            -> our reply
00 00 10   status             -> 40 00 10
00 f0 38   control            -> our reply
one of:    1f + 15,  12,  f0 3a
00 00 10 / 00 f0 38 again
80 00 18   no reply
one of:    f0 39,  00 00 11
```

So 0x38 comes about twice a second, 0x10 about once, 0x12, 0x15, 0x18, 0x1F
and 0x3A every 3.5 s, 0x11 and 0x39 every 7 s, and each scan address every
21 s. Our replies appear 40 to 90 ms after the request in the log; P1P2MQTT
gives 20 to 50 ms for a reply and a 120 to 140 ms timeout. Real timing needs
a scope or a logic analyser, the log cannot show it.

## Packets between the main controller and the indoor unit

The component only listens to these.

### 0x10 operating status

Request `00 00 10`, 20 bytes. Component: **ignored**.

```
00 62 02 19 00 31 00 02 00 00 00 00 00 80 40 00 00 00 00 00
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| 0 | 00, 01 | Power: 00 off, 01 on | capture |
| 1 | 60, 62, 67 | Target mode: 60 fan, 62 cool, 67 dry seen; 61 heat and 63 auto from P1P2MQTT | capture |
| 2 | 00, 02 | Active side: 00 in fan only, 02 in cool and dry, 01 heat. Reads 02 with the unit off, so it is not the compressor | capture |
| 3 | 17..19 | Target temperature | capture |
| 5 | 11, 31, 51 | Fan speed: low, medium, high | capture |
| 7 | 02 | Unknown | |
| 13 | see below | Running state bits | capture |
| 14 | 40 | Unknown | |

Running state, byte 13 of the request and 14 of the reply. The reply changes
first, by up to a second.

| Bit | Meaning |
|---|---|
| 01 | Unit on |
| 02 | Unknown. Often set for a second or two before the compressor starts and cleared before it stops, but the compressor also starts without it (05, 25, 27), and it comes on for about 30 s with the unit off (82) |
| 04 | Indoor fan commanded on |
| 20 | Compressor running |
| 80 | Indoor fan stopped |

| Value | Seen when |
|---|---|
| 80 | Off |
| 82 | Off, from 12 s after switching off until switched on again 25 s later |
| 05 | On, fan running, compressor stopped (cool at rest, or fan only) |
| 07 | About to start the compressor; also 30 s in fan only |
| 27 | Cooling or drying, compressor running |
| 25 | For 1 to 2 s as the compressor stops |
| a2 | For 5 s after switching off with the compressor running, then 82, then 80 |
| 81, 83, a3 | Dry starting: fan stopped for 66 s, then bit 02, then compressor, then 27 |

The compressor bit agrees with the coil temperature (0x11) and the speed
bytes in 0x1F in every capture.

Reply `40 00 10`, 20 bytes. Component: **ignored**.

```
00 00 62 02 19 00 31 00 3a 00 00 00 00 00 80 00 00 00 00 80
```

The same fields one byte later: mode at 2, active side at 3, target at 4, fan
at 6, running state at 14. Byte 8 is 3A as in P1P2MQTT. Byte 19 is 80 here,
07 in P1P2MQTT.

The main controller also sends the request once with direction 80
(`80 00 10`) each time the unit is switched on or off at the wall controller,
about a second before the ordinary request changes. Byte 0 is the new power
state and byte 14 is 00 where the ordinary request has 40. No reply.

```
80 00 10 01 62 02 19 00 11 00 02 00 00 00 00 00 80 00 00 00 00 00 00
```

### 0x11 temperatures

Request `00 00 11`, 11 bytes. Component: **decoded**, bytes 5..6 as the
indoor temperature (the climate entity's current temperature).

```
00 00 00 00 00 1b 10 00 00 00 00
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| 5..6 | 1b 10 | f8.8, 27.06. The main controller's own sensor | P1P2MQTT, capture |

Reply `40 00 11`, 13 bytes (8 in P1P2MQTT). Component: **decoded**.

```
00 00 00 00 00 1e 20 00 00 00 00 1b cc
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| 5..6 | 1e 20 off, 18 xx cooling | f8.8. Published as "outdoor intake". It is the indoor unit's return air: 30.1 with the unit off, falling to 24.3 within minutes of cooling starting. P1P2MQTT agrees | capture |
| 11..12 | 1b cc off, 07..0a cooling | f8.8. Published as "coolant". Refrigerant at the indoor coil: 27.8 off, 7 to 10 with the compressor running, back to 20 within two minutes of it stopping | capture |

### 0x12

Request `00 00 12`, 15 bytes. Reply `40 00 12`, 7 bytes. Component:
**ignored**. Not in P1P2MQTT.

```
00 08 00 00 35 8f a5 01 00 00 00 00 00 00 00
00 00 03 00 1e c2 00
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| request 4..7 | 35 8f a5 01 | Constant over 5 minutes. Unknown | capture |
| reply 2 | 03 | Unknown | capture |
| reply 4..5 | 1e 8c, 1e a8, 1e c2 | f8.8, 30.5 to 30.8. The same sensor as 0x1F bytes 1..2 | capture, guess |

### 0x15

Request `00 00 15`, 18 bytes, answered with type FF and no payload
(`40 00 ff`). Component: **ignored**.

```
10 00 00 f0 ff ff 00 f0 ff ff 00 f0 ff ff 00 f0 ff ff
```

Four groups of `00 f0 ff ff` after a leading 10. The FF reply looks like "not
supported". Not in P1P2MQTT, which has the FF reply answering 0x1F instead.

### 0x18

`80 00 18`, 8 bytes, no reply. Component: **ignored**.

```
00 00 00 00 00 00 00 00
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| 0 | 00, 01 | Unit on, following the power byte by 2 s. Not the compressor: it stays 01 while the compressor is stopped | capture |

### 0x1F

Request `00 00 1f`, no payload. Reply `40 00 1f`, 20 bytes. Component:
**ignored**. P1P2MQTT's unit answers this with FF; this one returns data.

```
00 a8 1e e6 1b 21 ff 23 00 00 00 00 00 00 00 00 02 00 00 80
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| 0 | 00; 17..32 running | Compressor speed: 0 when stopped, 23 after a start, ramping to 46 to 50 | capture, guess |
| 1..2 | 8c 1e, a8 1e, c2 1e | Fraction first, then degrees: 30.5 to 30.8 off, 27 cooling. Tracks 0x12 reply 4..5 | capture, guess |
| 3..4 | e6 1b, 02 1c | Fraction first: 27.9 off; 33 with the compressor running, 23 a few minutes after it stops | capture, guess |
| 5 | 21 off, 2b..34 on | Whole degrees, rises with running | guess |
| 6 | ff | Unknown | |
| 7 | 23 off, 1f..2d on | Whole degrees | guess |
| 10..11 | 00 00, 08 53..56 | Zero when stopped for a while | |
| 13 | 00; 0a, 1a..38 | Second speed-like value: 0 stopped, 10 just before a start, 26 to 56 running | capture, guess |
| 16 | 02 | Unknown | |
| 19 | 80 | Unknown | |

### 0x20 scan

Request `00 NN 20` for NN 00 to 10, one byte `34`. Only address 00 answers.
Component: **ignored**.

Reply `40 00 20`, 20 bytes:

```
01 23 b0 00 20 10 20 10 24 00 00 40 2c c7 70 0d 80 14 0f 70
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| 9..10 | 00 00 | Warning (00 00 none; 01 91 seen on the other unit) | P1P2MQTT |
| others | | Unknown, constant | capture |

### 0xA1 and 0xB1 names

Seen once in 5 minutes. Component: **ignored**.

| Packet | Payload |
|---|---|
| `00 00 a1` | 16 zero bytes |
| `40 00 a1` | 00, then "RZQ100LV1", zero padded |
| `00 00 b1` | 18 zero bytes |
| `40 00 b1` | 18 zero bytes: the indoor unit sends no name |

### `80 80 00`

No payload, no reply, once per scan round. Unexplained in P1P2MQTT too.
Component: **ignored**.

## Packets to the auxiliary controller

The component must answer these.

### 0x30, 0x31, 0x32

Sent when the auxiliary controller starts answering (capture
`20261216-bus-rejoin.log`, after a reboot with the unit running). Within one
second the main controller sends 0x30, then 0x38, 0x39, 0x32, 0x3A, 0x35 and
0x36, and from then on the normal cycle.

| Packet | Payload | Component's reply |
|---|---|---|
| `00 f0 30` | `00 23 b0 00 20 11 1f 10 00 00 00 2c c7 70 0d 80 14 0f 70 02` | no payload |
| `00 f0 32` | `c0 00 00 00` | `01` |

The 0x30 payload shares most of its bytes with the 0x20 reply
(`23 b0 00 20`, `2c c7 70 0d 80 14 0f 70`), as P1P2MQTT guessed. 0x31 was
not sent.

### 0x35 and 0x36 names

Once in 5 minutes. Component: logs the name and acknowledges with no payload.

| Packet | Payload |
|---|---|
| `00 f0 35` | "RZQ100LV1", zero padded to 19 |
| `00 f0 36` | "5U7/112", zero padded to 19 |

### 0x38 operation control

Request `00 f0 38`, 20 bytes (16 in P1P2MQTT). Component: **handled**.

```
00 00 62 02 19 00 31 00 11 00 31 01 00 2a 10 c0 38 18 c7 30
```

| Byte | Seen | Meaning | Source | Component |
|---|---|---|---|---|
| 0 | 00..03 | Power: 00 off, 01 on. When the wall controller switches, 02 (turning off) or 03 (turning on) for one cycle first. Bit 0 is the state | capture | Compared with 00, so 02 reads as on for a cycle |
| 2 | 60, 62, 67 | Target mode, as 0x10 byte 1. When the wall controller changes mode it sends the new mode with 90 added for one cycle first: f0, f7, f2 | capture | Mode. The marked value is echoed in the reply and decoded as "off" |
| 3 | 00, 02 | Active side, as 0x10 byte 2 | capture | Not used; the action comes from the 0x10 reply |
| 4 | 17..19 | Cooling setpoint. Also the setpoint in fan only and dry | capture | Target in cool only |
| 5 | 00, 80 | 80 for one cycle when the wall controller changes the setpoint | capture | |
| 6 | 11, 31, 51 | Cooling fan: low, medium, high. Bit 7 set for one cycle when the wall controller changes it (91, b1, d1) | capture | Fan mode. The flag is echoed in the reply |
| 8 | 11 | Heating setpoint, 17 | P1P2MQTT | Target in heat only |
| 9 | 00 | 80 for one cycle on a change | P1P2MQTT | |
| 10 | 11, 31 | Heating fan, as byte 6. The wall controller changes only the fan of the current mode | capture | Copied to the reply |
| 11 | 01 | Unknown | | Copied to the reply |
| 13 | 2a | Unknown | | |
| 14 | 10 | P1P2MQTT has 00 or 01 here, 01 to confirm clearing an error | | |
| 15 | c0 | "Fan mode?" in P1P2MQTT | P1P2MQTT | Copied to the reply |
| 16 | 38 | Unknown | capture | |
| 17 | 18, 19 | 19 while the wall controller's display is awake (from a button press until about 30 s after the last) | capture | |
| 18..19 | c7 30 | Unknown | capture | |

The wall controller's "auto" mode does not appear in its requests. With the
display showing auto the mode byte is 62 (cool) and no packet differs from
plain cool; the controller chooses the side itself. Switching the display
between auto and cool sends nothing.

Mode 63 works in the other direction only. Sent in the reply, it puts the
wall controller's display into auto; its next request carries f2 and then
62, the side it chose. So the auxiliary controller can set auto but cannot
read it back, and cool (62) set from Home Assistant while the display is in
auto leaves it in auto. Not tried: whether heat (61) or another mode from
Home Assistant takes the display out of auto.

Reply `40 f0 38`, 17 bytes (15 in P1P2MQTT):

```
00 62 19 00 31 00 11 00 31 01 00 00 00 c0 00 00 00
```

| Byte | Meaning | Component |
|---|---|---|
| 0 | Power 00 or 01 | Request bit 0, or the new state |
| 1 | Mode | Copied, or the new mode |
| 2 | Cooling setpoint | Copied, or the new target in cool |
| 3 | 00 | Set to 80 with a mode change |
| 4 | Cooling fan | Copied; new speed with bit 7 set on a change |
| 6 | Heating setpoint | Copied, or the new target in heat |
| 8 | Heating fan | As byte 4 |
| 9 | Copy of request byte 11 | |
| 13 | Copy of request byte 15; 20 or'd in when power is on | |

Changes made in the reply are adopted by the wall controller on its next
request, about half a second later (capture `ha-off-cool-setpoint-fan`):

| Change | Reply bytes | Result |
|---|---|---|
| Off | byte 0 = 00 | Unit off, no 02 step |
| Cool | byte 0 = 01, byte 1 = 62, byte 3 = 80 | Unit on in cool |
| Setpoint 24 | byte 2 = 18, no flag | Adopted |
| Fan low | bytes 4 and 8 = 91 | Both the cooling and heating fan become 11 |
| Auto | byte 1 = 63, byte 3 = 80 | Display shows auto; requests carry f2, then 62 |

P1P2MQTT shows bit 7 clear in reply bytes 4 and 8 and does not mention 80 in
byte 3; both are accepted here.

### 0x39 filter

Request `00 f0 39`, 13 zero bytes with the filter clean (11 in P1P2MQTT, with
`03 0f` at 8..9). Component: filter sensor is on when byte 6 equals 02.

Reply `40 f0 39`, 5 zero bytes. Byte 0 resets the filter alarm on other
units (00 in one P1P2MQTT document, FF in another); not tried here.

### 0x3A

Request `00 f0 3a`, 12 bytes. Not in P1P2MQTT. Component: acknowledges with 8
zero bytes without reading it.

```
02 00 00 00 07 00 1e 00 1e 00 80 80
```

Bytes 6 and 8 are whole degrees: both 30 with the unit off; 24 to 25 and 26
to 29 while cooling. Byte 6 follows the return air (0x11 reply 5..6). Byte 8
is not identified.

## What the component gets wrong or misses

Each is from the captures unless marked. Items 1, 3, 4 and 5 are fixed in
the code and item 2 is a naming question; the rest are open.

1. The climate action comes from 0x38 byte 3, the active side. It reads cool
   whenever the mode is cool, including the four minutes the compressor was
   stopped. The compressor is bit 20 of the 0x10 running state.
2. "Outdoor intake" (0x11 reply 5..6) is the indoor unit's return air.
3. The wall controller's mode-change marker (f0, f2, f7) is echoed in the
   reply and decoded as an unknown mode, which shows as off for a cycle.
4. The wall controller's fan change flag (bit 7) is echoed in the reply.
5. Power values 02 and 03 are compared whole: 02 reads as on for a cycle.
6. A setpoint from Home Assistant is dropped in dry and fan only, and not
   read back in those modes. The unit carries the cooling setpoint in both.
7. Home Assistant is offered an auto mode (63). It sets the wall
   controller to auto, but the mode read back is cool or heat, so Home
   Assistant shows heat/cool for a second and then cool, and setting cool
   afterwards does not leave auto.
8. A fan change from Home Assistant sets the heating fan as well as the
   cooling one; the wall controller keeps them separate.
9. A heating setpoint of 17 is below the 18 minimum the component offers
   (from the off capture; heat not tested).
10. The filter test is an equality; there is no filter reset (not tested,
    the filter alarm was not up).
11. Packets 0x12, 0x15, 0x1F, 0x20, 0xA1 and 0xB1 are not used. (They are
    logged when they change, and a type missing from this file is logged as
    a warning.)

## Overnight run, 2026-12-15 to 16

Twelve hours on the build with the fixes for items 1, 3, 4 and 5, logging at
DEBUG (changes only), log not kept in the repo:

- One receive error (`Bad parity`, a minute after boot); no CRC errors and
  no undocumented packet types.
- Compressor on 00:19 to 00:40, 09:04 to 10:14 and from 11:37; the action
  read cooling in those periods and idle between, the compressor sensor
  the same.
- Off and on at the wall controller four times: power 02 and 03 each read
  correctly in the same cycle. The offs are the wall controller's auto-off
  timer, set to 90 minutes here (on 09:02:36, off 10:32:36; on 11:35:59,
  off 13:05:59). A timer off looks the same on the bus as a button press:
  power 02 for one cycle.
- A fan change at the wall controller (91): the reply carried 11.
- `80 00 10` seen for the first time, see 0x10.
- No mode change at the wall controller happened, so the mode marker fix
  (item 3) is tested only on the host.

## On Greg's dev branch, 2026-12-16

The same changes repeated on the branch rebased onto `dev` (non-blocking
transmit): off, cool, setpoint and fan from Home Assistant; fan, setpoint
and mode from the wall controller. All adopted within half a second, no
errors, no `TX busy`. A mode change at the wall controller (f0, f2) showed
in Home Assistant as fan only and cool with no off in between, which
confirms item 3 on the unit. `80 00 10` is also sent when the power change
comes from Home Assistant.

Twenty-four hours on that build (2026-12-16 16:47 to 2026-12-17 16:57,
DEBUG log, not kept in the repo): no receive errors of any kind, no
`TX busy`, no "took a long time" warnings, no undocumented packets. Nine
compressor runs and fifteen power changes, all followed. Five of seven
complete runs ended exactly 90.0 minutes after power-on, including one
switched on from Home Assistant, so the wall controller's auto-off timer
starts whichever side switches the unit on.

## Captures still needed

- heat, and a mode change to and from it
- fan only, dry or heat set from Home Assistant with the wall controller in
  auto: does the display leave auto?
- the filter alarm, when it next comes up
- bus power-up from cold, for 0x31
