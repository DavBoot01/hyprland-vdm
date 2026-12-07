# Test fixtures

`monitors-*.json` hold the identity fields of `hyprctl -j monitors all` (name, make, model, serial, disabled) for the identity resolver tests.

| File | Setup | Source |
|---|---|---|
| `monitors-home.json` | Laptop panel off, two identical MSI monitors told apart by serial | Recorded on a real setup, serials replaced |
| `monitors-work.json` | Laptop panel and two AOC monitors | Built from the kanshi configuration; to be replaced by a recording |
| `monitors-meeting.json` | Laptop panel, meeting-room display, unknown projector | Built from the kanshi configuration; to be replaced by a recording |

Record a new one with:

```sh
hyprctl -j monitors all | jq '[.[] | {name, make, model, serial, disabled}]' > tests/fixtures/monitors-<setup>.json
```

Replace the serials with made-up ones (`SN0000001`, …) before committing: they identify real devices.
