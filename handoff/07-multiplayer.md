# 07 · Verify native multiplayer

1. Read [the protocol](../docs/multiplayer.md) and [input versions](../docs/physics.md). Keep tests isolated to local loopback. The native protocol is not Windows wire-compatible.

2. Check native version rejection, malformed packets, host/join settings, disconnection, start barrier, synchronized countdown and replay metadata. Use two private profiles. Do not broadcast discovery packets on a real network.

3. Exercise delayed remote samples, restart, reconnect handling, finish and rematch. Compare both peers’ simulation checksums at matching ticks and isolate the first divergence. Keep presentation interpolation separate from collision state.

4. Record pass/fail by edition and peer role. Mark any unexercised transition NOT TESTED. Real LAN, Tailscale and physical client checks need appropriate machines and authorization.

[Next: Studio and mods](08-studio-mods.md) · [Handoff index](README.md)
