# s7-cli

`s7-cli` follows s7-lean's command-line contract
([docs/CLI.md](https://github.com/gijzelaerr/s7-lean/blob/main/docs/CLI.md)), which every port shares.

```console
s7-cli --host 192.168.1.10 read db 1 0 16
s7-cli --host 192.168.1.10 read m 0 --as u16
s7-cli --host 192.168.1.10 read c 0 10
s7-cli --host 192.168.1.10 state
s7-cli --host 192.168.1.10 info
s7-cli --host 192.168.1.10 blocks info db 1
s7-cli --host 192.168.1.10 --allow-write write db 1 0 01020304
s7-cli --host 192.168.1.10 --allow-write cpu stop
```

Commands that can change controller state need `--allow-write` and fail before connecting without it.
`clock`, `blocks list` and `info` print their own text (the contract leaves it open).
