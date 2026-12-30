# Network Race

Use **Network Race** in the game menus or **Tools → Network Race** in the launcher. Use the same native build, game edition and unmodified data on every machine. Each participant needs a copy of the game. This is a native protocol, not a way to join the Windows game. No central service, account or internet connection is needed.

In the game menus choose **Start Network Game** or **Join Network Game**. **Connection settings** edits the addresses and port described below. Select the direct entry or an advertised race and use the forward arrow to choose your name, rider and board. Only the host chooses a course. There is no separate server to start: the waiting room opens the connection, and leaving it disconnects. After the last round, use Back from the totals to review individual rounds or OK to return to setup.

If you quit while loading or racing, you return to the Network Menu without a results page. Losing the connection to the last other rider shows a disconnect notice instead.

1. Pick a different name for each rider, then select a character and board from the game’s roster. Names are case-sensitive. With the name field focused, type up to nine characters (letters including Å, Ä and Ö, digits, spaces, hyphens and periods). Use an arrow key to leave the field. An empty name or a comma prevents continuing. The launcher and command line accept up to 19 characters. A longer saved name is not shortened when the menu opens.
2. Host: select the downhill course and lighting. For a live waiting room everyone must use the game menus. For scheduled rounds use the launcher or CLI instead. Bind to the address on the network you intend to use. `127.0.0.1` is local to this computer; `0.0.0.0` listens on all IPv4 interfaces. Use an exact list of allowed peer IPs for a private race. Otherwise anyone who can reach the listener can join. Advertising is optional and incompatible with private races.
3. Guests: enter the host's numeric IP and port. For a direct connection, leave **Discovery IP** blank. For a virtual LAN or Tailscale, use that interface's address, not the public internet address. Direct connections support IPv4 or IPv6. For LAN discovery the host must enable advertising. Use an IPv4 wildcard bind to receive broadcasts, or search the host's own IPv4 or IPv6 address. Routers need not forward broadcasts.
4. Check **Ready**. When at least two players are seated and all are ready, the host starts. The countdown waits for everyone to load. Each rider can use the keyboard or a controller. On a controller, A jumps and B combines cant and trick. F3 or controller Y returns you to the track. Esc or Backspace opens the command menu and pauses everyone at the next shared tick, even if you have finished and another rider is still racing. Close the menu to withdraw your request. If **PAUSE** remains on screen, another player still has their menu open. Confirm **Quit network game** to leave; if the host leaves the session ends.
5. After crossing the line, your rider coasts until the rest of the field finishes. Your time, splits and points are already fixed. The results table shows hundredths taken directly from your finish time. A missed checkpoint, timeout or disconnect before finishing counts as DNF. Finishers earn 10, 6, 4, 3, 2, 1, then zero points in finish order. Riders who finish on the same simulation tick keep lane order.
6. In the game menus, confirm the results to return to the waiting room. Your points carry over while you stay connected. For the host, **Back** from the waiting room reopens the track and lighting choices without disconnecting. Confirm to return to the room, or stop from the track screen to close it. Guests can stop directly from the waiting room. Everyone must ready up again, and only the host starts the next race. Scheduled rounds instead reuse the same field and track automatically. Neither mode changes single-player saves.

The place on your HUD is provisional. It compares your position with the predicted positions of connected riders. In a close race both screens can briefly show **1st**. Final positions and points use the recorded finishes, not those predictions.

Allow TCP on the host port (default 27999) and, only for discovery, UDP on that same port. **Use a trusted network.** Traffic is neither encrypted nor authenticated. IP filtering is not an identity check. Do not expose a public listener or forward router ports.

The host checks pending changes before starting. If a guest has cancelled Ready or reconnected, the lobby stays open until everyone is ready again. A guest who stops waiting or dismisses a lost connection returns to the Network Menu. After loading begins, new players cannot join. A rider who leaves during loading no longer counts toward the minimum of two players for the countdown.

## Command line

Two terminals on the same computer, using the default installation:

```sh
boarderzone-native --host-race data/levels/village/tracks/easy/resource_config.txt --name Alex --players 2 --rounds 2 --advertise
boarderzone-native --find-races 127.0.0.1
boarderzone-native --join-race 127.0.0.1 --name Robin
```

Use `--bind IP` on the host, `--port N` on each peer, repeated `--allow IP` instead of advertising for private play, and `--rider PLAYER_CONFIG BOARD_CONFIG` for a different setup. `--players` includes the host. CLI players automatically ready; the host waits up to 90 seconds for the full roster. Default round limit: 60,000 ticks, configurable with `--race-ticks` (1–120,000). Up to twenty rounds. `--headless` runs as fast as all peers allow. For an end-frame capture add `--dump-frame PATH.png`. `--record-ride` saves that participant's actions; keep every participant's log in lane order to repeat a race with `--ride-script`. Later rounds append `-2`, `-3`, etc. before the output extension. Select the same track, weather, rider and board on playback. A solo replay cannot reproduce a shared start or other riders.

For a local check without a second terminal, run `boarderzone-native --self-test-json --test-loopback`. The two peers use a temporary TCP port on `127.0.0.1`, with no announcements. Both steer from the Village Easy guide rather than exchanging positions. `native_checks.loopback_race` reports checksum comparisons, final confirmation and both riders’ results. This does not check a firewall, LAN discovery, latency or Windows compatibility.

Network recordings require the same starting lane, player count and protocol. A solo recording or a recording from an older network build cannot reproduce rider contacts. Plain, unversioned input scripts still work.

## Checking a recorded Network Race

Add `--record-network NEW.bzrace` when hosting or joining. Unlike `--record-ride`, **one recording contains all riders**. It includes their names, equipment, course, weather, committed controls and disconnects, not IP addresses, graphics or game assets. Use a new file outside the game installation. Rematches use `-2`, `-3` and so on before the extension. Keep recordings private unless the other players agree to share them.

```sh
boarderzone-native --host-race data/levels/village/tracks/easy/resource_config.txt --name Alex --record-network host.bzrace
boarderzone-native --join-race 127.0.0.1 --name Robin --record-network guest.bzrace
```

Afterwards, check either recording against the matching, unmodified installation, or compare the two players' files directly:

```sh
boarderzone-native --verify-network host.bzrace
boarderzone-native --compare-network host.bzrace guest.bzrace
```

Neither command opens a connection. Verification runs the complete field offline and checks every simulation step. Comparison needs no game files. It checks the roster, controls, disconnects and state checksums. Compare corresponding rounds: the scheduled lobby does not distinguish two rematches with identical settings.

- `PASS`: the recording was confirmed and every check matched. A time limit with unfinished riders can still be a correctly reproduced round.
- `PARTIAL`: a matching prefix ended without confirmation, for example after losing the connection. A file cut in the middle of a message or input/checksum pair is malformed, not a valid prefix.
- `FAIL`: `first_mismatch` identifies the first difference. Tick zero is the starting grid. Tick 301 is the state after input 300. Lanes are numbered from zero, with the host first.

Only `PASS` returns success. Changing protocol version, corrupt data or incompatible game files can prevent replay. These checks do not establish who caused a network problem.

## Native protocol version 21

Version 21 keeps connected riders in contact calculations after they cross the line, until the round ends. They can still knock another rider off balance, but their own finish times and places stay fixed. Forward and backward input can affect pitch during the automatic turn. Disconnecting removes the rider from contact. The packet layout is unchanged; earlier peers and network recordings are incompatible because positions can differ.

Version 20 adds live waiting rooms and changes recovery and initial board contact. Use the same version and room type on all peers. Ready applies only to the current round and course. Scheduled rooms retain the previous message layouts.

Version 19 changes how riders choose between simultaneous obstacle contacts and how some scenery fits the ground. The packet layout is unchanged, but the same controls can produce different motion. Update all peers together and record new inputs. Earlier native peers and versioned recordings are incompatible.

Version 18 added shared menu pause. Paused time adds no simulated ticks or recorded inputs.

Version 17 skips collision objects excluded by the active level mask. On a modified course an older peer could hit an obstacle that is absent for other riders. The packet layout is unchanged. Use matching game data and the same protocol on all computers.

Version 16 applies the human catch-up setting to network races. A rider near the front has a lower target speed. The penalty decreases with distance behind the leader and reaches zero at 60 metres. Each rider sees the last predicted positions of connected opponents. Older peers and network recordings are incompatible.

Version 15 uses the original server's six scoring places and corrects how riders separate from collision meshes. Earlier peers and network input recordings are rejected because both rider positions and round awards can differ. The packet layout is unchanged.

Version 14 applies the installed object's horizontal placement offset to recovery paths. A return to the course could otherwise put peers at different positions. The packet layout is unchanged. All players must use matching data and the same native protocol.

Version 13 updates terrain contact at the course edges, obstacle fitting and race gate placement. It rejects earlier peers and network input recordings before the race; the packet layout is unchanged.

Version 12 changes fence placement and collision groups. Use the same version on every computer, even when racing in daylight. The packet layout is unchanged.

Version 11 changes the [rider height](poses.md) sent to remote contact calculations after launch, recovery and falls. Version 10 corrected the transformed board width. Version 9 added mouse riding. Older peers cannot join, and discovery ignores queries and replies with a different version.

Version 8 added rider collisions. Each active rider can be knocked off balance by an opponent’s last reported motion. A recovery interrupts that motion until two fresh updates arrive. Disconnected and finished riders no longer collide. Version 7 corrected landing predictions, version 6 stance changes and board contact, version 5 body position during falls, version 4 solid fence panels and version 3 joystick readings.

Every TCP message starts with a two-byte big-endian payload length (1–4096), then one byte each for version and kind. Unrecognized versions, kinds and malformed or trailing fields are rejected. Integers are big-endian and unsigned except for the two signed stick axes. Strings are UTF-8 preceded by byte length (one byte). A rider is three strings (name, character config key, board config key) followed by a stance byte (0 regular, 1 goofy). Asset keys are restricted to installed game-relative paths, not host filenames. No game data is transferred.

| ID | Direction | Fields after version and kind |
|---|---|---|
| 1 Join | Guest → host | Edition string, rider |
| 2 Lobby | Host → guest | Edition, course, lighting strings; capacity, rounds (bytes), tick limit (u32), count and local lane (bytes), then each rider and ready byte |
| 3 Ready | Guest → host | Byte, 0 or 1 |
| 4 Load | Host → guest | No payload |
| 5 Loaded | Guest → host | Initial checksum u32 |
| 6 Start | Host → guest | No payload |
| 7 Input | Guest → host | Tick u32, one controls sample |
| 8 Field | Host → guest | Tick u32, cumulative disconnect bitmask (byte), eight controls samples in lane order |
| 9 Check | Host → guest | Completed tick count and checksum, both u32 |
| 10 Done | Guest → host, then host → guest | Completed tick count and final checksum, both u32 |
| 11 Error | Host → guest | Reason string |
| 12 Pause vote | Guest → host | Round u32, menu open (0 or 1) |
| 13 Pause state | Host → guest | Round u32, next unplayed tick u32, paused (0 or 1) |
| 14 Pause heartbeat | Either | Round u32 |
| 15 Live lobby | Host → guest | Lobby prefix through local lane, revision and completed races (u32 each), then each rider, ready byte and cumulative points (u32) |
| 16 Live ready | Guest → host | Ready byte followed by the lobby revision (u32) |

Each controls sample starts with a device byte, then a flags byte. From bit 0 to bit 7 the flags are left, right, forward, backward, cant, trick, jump and recover.

- **0 (keyboard):** The sample ends after the flags. All combinations are allowed.
- **1 (joystick):** Only cant, jump and recover may be set. Cant also triggers trick in the simulation. Two signed 16-bit values follow: X (right positive) and Y (down positive), each from −32768 to 32767. A centered stick `(0, 0)` remains a joystick sample, not a released keyboard.
- **2 (mouse):** Only jump and recover may be set. Two unsigned 16-bit counters follow: X and Y, each 0–1023 with neutral at 512. These are absolute readings after any recentering, not relative pointer movement.
- Other device bytes and invalid flag combinations are rejected.

The host occupies lane 0. The roster freezes at Load. After Done a live room returns to the lobby; scheduled rounds repeat Loaded through Done. Tick numbering restarts at zero. TCP supplies reliable order. Each player can queue eight ticks. The host waits for input from every connected participant before advancing. It broadcasts the ordered inputs, not client-reported positions or times. Every peer simulates every active rider at 100 Hz, including tricks, from the same grid; the first start crossing starts the field clock. A missing player freezes in place and stops contributing input. A silent player can stall the host for 20 seconds. There is no input prediction, rollback, migration or mid-race join. High latency or slow rendering can slow the whole race. State checks every 200 nonfinal ticks and on completion detect drift rather than masking it with corrections. These checks are for diagnostics, not security.

Rounds are numbered from zero. Each seat, including the host, has one pause vote. The host announces changes to the combined state, not individual votes. A disconnect removes that seat’s vote. During a pause, peers continue to exchange heartbeats and process incoming messages. Already queued inputs keep their tick numbers. The first tick after resume is the tick in the pause announcement; play does not fast-forward to make up elapsed wall time.

For discovery only, UDP query `BZL?`, version byte and eight challenge bytes, padded with zeroes to 128 bytes. The `BZL!` reply echoes version and challenge, then occupancy, capacity, host-name byte count, course-key byte count and the two strings. The sender address and port supply the endpoint. Hosts do not issue unsolicited broadcasts.

A `.bzrace` recording begins with `BZRACE1` and a line feed, followed by length-prefixed messages in the protocol above: **Lobby** (or **Live lobby**), **Loaded**, a **Field** and **Check** for every committed step, then **Done** after confirmation. Pauses and buffered inputs that never ran have no steps. The recording checks every tick even though the network exchanges periodic checks only.

## Comparison with the original

Static traces, not a paired Windows run. `B` = BoarderZ, `E` = Supreme, `S` = Supreme_Server, `G` = Supreme_Game. See [research](research.md#network-race) for manual and community sources.

- B/E `40a8c0` returns from the results to the host or guest waiting room. In both editions S `10007460`, `10005610` and `10006700` preserve the room and cumulative points, clear the previous round's load acknowledgements and use the master's next course choice. In a native two-player check on both installations the host changed night to day, the second rider won the rematch and both ended on 16 points.

- B `4121f3`, `411ed5`, `4172f7` and S `100019c0`, `10009c60`, `10009d80` use Tenor/WSA, TCP 16210 and discovery UDP 16210/16220. S `10001bad` requests an additional UDP session port. The menus separate server startup from creating a game. B `40b40d` and `4349b0` choose Tracks, not ramp or pipe. A working direct-IP entry in the original is unconfirmed.
- S `10006430` compares the requester with the master. S `100067c0` changes lobby phase, `10006fa0` counts loaded or excused players against the remaining roster before sending Start. B `40b3e0` has no visible two-player check. The explicit ready toggle, two-player minimum and opt-in announcement policy are native choices.
- In both editions the game requests a pause at `414440` and withdraws it at `414480` around the network command pages (`426840`). S `10007460` combines the requests, and G `10121680` (US) / `101215e0` (EU) keeps polling while the pause display is up. The native game uses its own ordered messages, not the Windows packet format or keepalive counter.
- G `10121f07` selects the marker at the assigned ordinal modulo marker count, starting at the first authored marker. Mode 8 uses no per-lane countdown stagger. S `10006ddd` assigns ordinals by player key; native uses host then guests. G `101217a3` schedules a local four-second deadline before releasing the countdown. The native load barrier does not reproduce that extra delay.
- In both editions G `1009482d` skips the human slowdown for `Race_Controller`, not for `Multiplayer_Controller`. G `100948ee` applies it before movement, using distances to the finish. Native peers use the same sampling schedule and wait for two remote samples before including an opponent. The original's first remote position before delivery is not verified.
- G `10121c45` and `10122020` send the display position, compressed rotation and pose immediately and then every seven ticks. G `10083210` and `10082ce0` reconstruct motion from two samples, limiting extrapolation to 30 ticks from the older sample. Older samples are ignored. A changed two-bit recovery count discards both timestamps, even at the latest tick. Ordinary duplicates do not change the velocity. G `100831f0` requires two fresh samples for contact. The remote model has mass 100 (`100824c0`) and ignores the return impulse (`10082590`).
- Native peers still exchange only inputs. Each reconstructs the other riders’ snapshots locally, with delivery fixed to the following tick and a default camera per lane for contact calculations. Changing the view does not affect that schedule. This is not a reproduction of Windows packet loss or latency.
- In both editions G `10082f50` draws an opponent from the latest animation at the predicted position and orientation. One valid sample is enough to update the picture. A recovery holds the last picture until the first fresh sample, even while the rider’s contact points are moving. The [rider’s shadow and spray](rendering.md#rider-shadows) follow separate points on the body and board.
- B `434eaf` orders standings by descending signed score. The five awards at B `43bf34` are for a temporary result list. In both editions S `100061b0` awards points once per active rider in finish-report order. Native peers process finishes in tick and lane order rather than receiving separate finish messages. B `40a915` returns to a wait page after OK. Native DNF handling and automatic scheduled rematches are not verified Windows behavior.
