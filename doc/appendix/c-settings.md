# Appendix C: Settings

[Contents](README.md)

Every connection setting: its name, the same in options
(`trl_options_set`), a URI's query and a service file; its variable of
the environment, if it has one; what it says; and its default
[CLIENT Where settings come from]. Each is taken from the first layer
that has it: the program's options or URI, the service's section, the
environment, the defaults. A variable set but empty gives nothing.

| Setting | Variable | What it says | Default |
|---|---|---|---|
| `host` | TURBOREL_HOST | The servers, by name or address, comma-separated; each may carry its port as `name:port`, an IPv6 address as `[address]:port`; a path names a Unix socket (on Windows, a named pipe) | `localhost` |
| `port` | TURBOREL_PORT | The port of each host that carries none: one for all, or one each, comma-separated | 7422 |
| `user` | TURBOREL_USER | The user to connect as | none: it must be given |
| `password` | TURBOREL_PASSWORD | The user's password | the password file's |
| `tls_mode` | TURBOREL_TLS_MODE | `disable`, `prefer`, `require`, `verify-ca` or `verify-full`; a Unix socket or a named pipe uses no TLS whatever the mode | `verify-full` |
| `channel_binding` | | `disable`, `prefer` or `require` | `require` for SCRAM over TLS that `verify-ca` or `verify-full` verifies, else `prefer` |
| `application_name` | TURBOREL_APPLICATION_NAME | The program's name, sent as the connection attribute `application`, at most 1024 bytes, a longer one refused (SQLSTATE 08001) before any host is tried | none |
| `connect_timeout` | TURBOREL_CONNECT_TIMEOUT | Whole seconds each step of connecting waits; 0 for no limit | 30 |
| `service` | TURBOREL_SERVICE | The section of the service file to read | none |
| `service_file` | TURBOREL_SERVICE_FILE | The service file | `~/.turborel_service.conf` |
| `passfile` | TURBOREL_PASSFILE | The password file | `~/.turborel_pass` |
| `target` | | `any`, `read-write` or `read-only` | `any` |
| `load_balance` | | `disable`, the hosts tried in order, or `random` | `disable` |
| `tls_roots` | TURBOREL_TLS_ROOTS | A PEM file of the certificate authorities trusted | none |
| `tls_system_roots` | | `true` to trust the platform's authorities too | `false` |
| `tls_certificate`, `tls_key` | | PEM files of the client's certificate chain and key, to present | none |
| `server_name` | | The name the server's certificate is checked against | the host's |
| `tls_least_version` | | `1.2` or `1.3`, the least version of TLS taken | `1.3` |
| `tls_key_exchange` | | The key exchange groups offered, by commas, in order, of `X25519MLKEM768`, `SECP256R1MLKEM768`, `MLKEM768`, `MLKEM1024`, `X25519`, `SECP256R1` and `SECP384R1`; a group the TLS library lacks is left out | `X25519MLKEM768,X25519,SECP256R1,SECP384R1` |
| `database` | TURBOREL_DATABASE | The database, of those the server serves, an identifier *(extension)*; a URI's path names it too; on a node of a cluster, a range's database is RANGE_n | none, the server's default, on a compute node or a follower its default range |
| `role` | TURBOREL_ROLE | The role the session sets as it signs in, as SET ROLE of it would, over the user's default role *(extension)* | none, the user's default role |
| `range` | TURBOREL_RANGE | The range of a cluster the connection is for, a whole number from 1, sent as Hello's attribute `range`; a node that does not write it sends the connection on to the one that does *(extension)* | none |

A client certificate and key may be held in memory instead of
`tls_certificate` and `tls_key`, by `trl_settings_present_pem`. The
key exchange groups are offered where the TLS library the driver is
built with has them; one it lacks, as a library without ML-KEM lacks the
ML-KEM groups, is left out, and a list it has none of is refused. A service file cannot set `service` or `service_file`. `~` is the home
directory: HOME, or on Windows USERPROFILE.
