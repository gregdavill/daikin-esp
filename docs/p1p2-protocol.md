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
| `captures/20261215-off.log` | Unit off, 300 s, about 27 C indoors | 3141, no CRC errors |

Everything below is from the unit **off**. Fields that only move when it runs
(compressor state, change flags, fan speeds, heat mode) are from P1P2MQTT
until a capture confirms them. The captures still needed are listed at the
end.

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
| 0 | 00 | Power: 00 off, 01 on | P1P2MQTT |
| 1 | 62 | Target mode: 60 fan, 61 heat, 62 cool, 63 auto, 67 dry | P1P2MQTT |
| 2 | 02 | Active side: 00 fan only, 01 heat, 02 cool. Reads 02 with the unit off, so it is not the compressor | P1P2MQTT, capture |
| 3 | 19 | Target temperature, 25 | P1P2MQTT |
| 5 | 31 | Fan speed in bits 6..5; low bits `10001` | P1P2MQTT |
| 7 | 02 | Unknown | |
| 13 | 80 | Running state: 80 off, 05 standby, 27 or 2F compressor and fan on, A2 unload | P1P2MQTT; 80 matches the capture |
| 14 | 40 | Unknown | |

Reply `40 00 10`, 20 bytes. Component: **ignored**.

```
00 00 62 02 19 00 31 00 3a 00 00 00 00 00 80 00 00 00 00 80
```

The same fields one byte later: mode at 2, active side at 3, target at 4, fan
at 6, running state at 14. Byte 8 is 3A as in P1P2MQTT. Byte 19 is 80 here,
07 in P1P2MQTT.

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
| 5..6 | 1e 20, 1e 38 | f8.8, 30.1 to 30.2. Published as "outdoor intake". P1P2MQTT calls it the indoor unit's air intake (return air) | capture; meaning open |
| 11..12 | 1b b0, 1b cc | f8.8, 27.7 to 27.8. Published as "coolant" | capture; meaning is the code's |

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
| 0 | 00 | Heat pump: 00 off, 01 on | P1P2MQTT |

### 0x1F

Request `00 00 1f`, no payload. Reply `40 00 1f`, 20 bytes. Component:
**ignored**. P1P2MQTT's unit answers this with FF; this one returns data.

```
00 a8 1e e6 1b 21 ff 23 00 00 00 00 00 00 00 00 02 00 00 80
```

| Byte | Seen | Meaning | Source |
|---|---|---|---|
| 1..2 | 8c 1e, a8 1e, c2 1e | Fraction first, then degrees: 30.5 to 30.8. Tracks 0x12 reply 4..5 | capture, guess |
| 3..4 | e6 1b, 02 1c | Fraction first: 27.9 to 28.0. Close to 0x11 reply 11..12 | capture, guess |
| 5..6 | 21 ff | Unknown. As a signed fraction-first value, -0.87 | guess |
| 7 | 23 | Unknown. 35 | |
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

Not in the capture. The component acknowledges all three (0x30 and 0x31 with
no payload, 0x32 with `01`). They are expected when the bus starts.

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
| 0 | 00 | Power: 00 off, 01 on, 02 turning off, 03 turning on (one cycle each) | P1P2MQTT | Compared with 00, so 02 reads as on |
| 2 | 62 | Target mode, as 0x10 byte 1 | P1P2MQTT | Mode |
| 3 | 02 | Active side, as 0x10 byte 2 | P1P2MQTT, capture | Used as the action |
| 4 | 19 | Cooling setpoint, 25 | P1P2MQTT | Target in cool only |
| 5 | 00 | 80 for one cycle on a change | P1P2MQTT | |
| 6 | 31 | Cooling fan: bits 6..5 speed (11 low, 31 medium, 51 high), bit 7 on a change | P1P2MQTT | Fan mode |
| 8 | 11 | Heating setpoint, 17 | P1P2MQTT | Target in heat only |
| 9 | 00 | 80 for one cycle on a change | P1P2MQTT | |
| 10 | 31 | Heating fan, as byte 6 | P1P2MQTT | Copied to the reply |
| 11 | 01 | Unknown | | Copied to the reply |
| 13 | 2a | Unknown | | |
| 14 | 10 | P1P2MQTT has 00 or 01 here, 01 to confirm clearing an error | | |
| 15 | c0 | "Fan mode?" in P1P2MQTT, which also lists fan mode 0 manual and 3 auto | P1P2MQTT | Copied to the reply |
| 16..19 | 38 18 c7 30 | Unknown; not present on the other unit | capture | |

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

P1P2MQTT shows bit 7 clear in reply bytes 4 and 8 and does not mention 80 in
byte 3. The component's flags work on the author's unit and are left alone.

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

Bytes 6 and 8 are both 1e (30). Unknown.

## What the component gets wrong or misses

To be confirmed by captures with the unit running.

1. The climate action comes from 0x38 byte 3, the active side, which reads
   cool with the unit off. On in cool mode it reports cooling whether or not
   the compressor runs. The compressor state is 0x10 byte 13 and 0x18 byte 0.
2. "Outdoor intake" (0x11 reply 5..6) is the indoor unit's return air in
   P1P2MQTT.
3. A new setpoint is dropped in auto, dry and fan modes, and the setpoint is
   not read back in those modes.
4. Power values 02 and 03 are not handled.
5. A heating setpoint of 17 is below the 18 minimum the component offers.
6. The filter test is an equality; there is no filter reset.
7. Packets 0x10, 0x12, 0x15, 0x18, 0x1F, 0x20, 0xA1 and 0xB1 are not used.
   (They are logged when they change, and a type missing from this file is
   logged as a warning.)

## Captures still needed

Each held for 3 minutes, named `DATE-STATE.log`:

- cool with the compressor running; cool at the setpoint
- heat; fan only; dry; auto
- each fan speed
- a setpoint change, a mode change and on/off, once from the wall controller
  and once from Home Assistant
- off to cool from Home Assistant (issue 12)
- the filter alarm, when it next comes up
- bus power-up, for 0x30, 0x31 and 0x32
