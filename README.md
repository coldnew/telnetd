# telnted — Standalone Telnet Server Daemon for Linux

A minimal standalone telnet server, ported from [toybox](https://landley.net/toybox/) `telnetd` pending toy.

## Build

```sh
cmake -B build
cmake --build build
```

## Usage

```
telnted [-F|-i] [-w SEC] [-p PORT] [-b ADDR[:PORT]] [-l LOGIN] [-f ISSUE_FILE] [-K] [-S]
```

| Flag             | Description                                              |
|------------------|----------------------------------------------------------|
| `-l LOGIN`       | Exec LOGIN on connect (default: `/bin/login`)            |
| `-f FILE`        | Display FILE as issue banner (default: `/etc/issue.net`) |
| `-K`             | Close connection as soon as login exits                  |
| `-p PORT`        | Port to listen on (default: 23)                          |
| `-b ADDR[:PORT]` | Address to bind to                                       |
| `-F`             | Run in foreground                                        |
| `-i`             | Inetd mode (stdin/stdout is the socket)                  |
| `-w SEC`         | Inetd wait mode, linger time in seconds                  |
| `-S`             | Log to syslog                                            |

## Examples

### Standalone daemon on port 2323
```sh
telnted -p 2323
```

### Foreground with debug output
```sh
telnted -F -p 2323
```

### Inetd mode
```sh
# /etc/inetd.conf
telnet stream tcp nowait root /usr/sbin/telnted telnted -i
```

## License

BSD-2-Clause (toybox license — see `toybox/LICENSE`).
