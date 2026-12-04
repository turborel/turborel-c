# TODO

Open work, by milestone. The milestones and their items are the same in
every Turborel driver, and each item names the rows of
[CONFORMANCE.md](CONFORMANCE.md) it marks done. An item covers only the
rows CONFORMANCE.md still marks "not yet"; one whose rows are all done
leaves this file, and git keeps its history. How the driver is built is
in [RULES.md](RULES.md).

Code never cites this file (R-DOC-5).

Every milestone, M0 to M8, is done: every row of CONFORMANCE.md was
checked against turborel-client and the spec at 045e42a9 in M8's audit,
what it found fixed, tested or recorded in RULES.md D8, and the coverage
floor held (RULES.md D7). What Turborel's main added at 3a07189e is open:

- The refusals of opening a connection: 08T01 given whole and never
  retried, no next host tried; a refusal before Hello read when Hello
  cannot be written; Notice 01T03 before Ready. P-OPEN-9, P-OPEN-10,
  P-OPEN-11, P-ERRN-7, P-ERRN-8, C-HOSTS-9.
- The database and the role a session signs in to: the capabilities
  `database` and `role`, Hello's tails 21 and 22 and ChangeUser's tail
  22, the settings `database` and `role`, TURBOREL_DATABASE and
  TURBOREL_ROLE, the URI's path. P-TAIL-21, P-TAIL-22, P-CAP-24,
  P-CAP-25, P-HELLO-3, P-HELLO-4, P-RESET-3, P-CHUSER-4, C-OPT-24,
  C-OPT-25, C-OPT-26, C-URI-3, C-URI-4.
- TLS 1.3 alone by default, `tls_least_version` and `tls_key_exchange`,
  the ML-KEM groups where the TLS library has them. C-CONN-16, C-OPT-22,
  C-OPT-23.
- A client certificate and key held in memory. C-CONN-17.
