# Appendix B: Errors

[Contents](README.md)

This appendix lists the SQLSTATEs the driver reports: those it raises
itself, those its methods meet from the server, and the classes the
server sends, with how each reaches a program and which end the
connection. Turborel's own
[Appendix A: SQLSTATE and SQLCODE](https://github.com/turborel/turborel/blob/main/doc/appendix/a-sqlstate.md)
gives every SQLSTATE and SQLCODE the server sends, each in full.

## How a failure reaches a program

A call that fails gives `TRL_FAILED`, and the handle keeps the failure:
its SQLCODE and SQLSTATE, its message, the rule it cites, its position,
whether a transaction is still active, and its diagnostics
([Errors](../client/30-errors.md)). A failure of SQLSTATE class 08, but
08003, ends the connection, as does TBS01 or TBR04, of a server whose
database serves nothing more, and one of class 28 and SQLCODE -919, a
login refused or a session whose user was dropped; a statement's class
28 has another SQLCODE and leaves the connection, as 28T02 and SET
SESSION AUTHORIZATION's 28000 do (Turborel's RULES.md D3720); every call on a lost connection fails at once with the failure
that lost it. Every other failure leaves the connection ready for the
next statement, and none is run again by the driver on its own. A warning, of class 01, does not fail the call: it is
the completion's SQLSTATE, a condition, or a notice
([Errors and Diagnostics](../user/10-errors.md)).

## The driver's own

Each carries the SQLCODE and SQLSTATE turborel-client gives the same
failure, and cites the rule `DESIGN`:

| SQLSTATE | SQLCODE | Raised of | The connection |
|---|---|---|---|
| 08006 | -919 | a connection lost, timed out, or whose server sent a message malformed or out of turn | lost |
| 08006 | -919 | a method needing a capability the server did not grant; query attributes past their bounds | kept |
| 28000 | -919 | a password or SCRAM over plain TCP; a SCRAM exchange the server did not prove, or one not bound where binding is required | not made |
| TB918 | -918 | memory not had for what a call does | kept |
| TB916 | -916 | a reply's value the driver cannot take, the rest of its statement's replies read past | kept |
| 0A000 | -900 | past Turborel's limits, as a value nested past 16 deep or an XML tree too large; not built in | kept |
| 22000 | -301 | a value the protocol cannot carry | kept |
| 22003 | -301 | a number out of range | kept |
| 22015 | -301 | an interval out of range | kept |
| 22021 | -301 | a string that is not UTF-8 | kept |
| 22032 | -301 | JSON text that is not valid | kept |
| 2200N | -301 | XML text that is not well-formed content | kept |
| TB910 | -910 | a misuse turborel-client has no case for | kept |

## What the driver's methods meet

| SQLSTATE | SQLCODE | Of |
|---|---|---|
| 00000 | 0 | success |
| 01003 and the rest of class 01 | 0 | a warning: the completion's SQLSTATE, a condition, or a notice |
| 01T01 | 0 | a notice: Reset or ChangeUser rolled back the transaction that was active |
| 01T03 | 0 | a notice before Ready, or after Reset or ChangeUser: the user's default role, granted no more, was passed over |
| 02000 | 100 | a query that returned no row |
| 08004 | -919 | a login, or a ChangeUser, refused by the server: past its connection limit, before Hello, of a version it does not serve, or begun as the database was opened again, when connecting again is enough; of several servers, the next is tried, and one refused so is never told as credentials refused |
| 08006 | -919 | the server ending the connection, as of a session of a service of the server's that has since ended |
| 08007 | -922 | a commit in doubt: its outcome is unknown, so the COMMIT is never sent again nor the transaction replayed, and no other server tried; given whole, the connection lost, and the program decides |
| 08T02 | -919 | a login refused while the database is opened again in place, as a replica's node starts, is deposed or takes over, or while a replica's database made anew, or whose log was lost, awaits its group's state; it passes once the database is open or the state installed, and connecting by settings makes its round of the hosts again within the connect timeout, as [Settings](../client/26-settings.md) says |
| 08T01 | -919 | a login, or a session's next request, refused while the database is held REFUSED, its message the operator's; given whole, never retried, and no next server tried |
| 08T03 | -919 | a login sent on by a node of a cluster that does not write the range named, its detail the host and port of the node that does: connecting by settings tries that node at once, as far as three times in a row (Turborel's RULES.md D3610) |
| 08T05 | -919 | a login refused by a node of a cluster that serves several ranges and has no default range, the connection naming no range and no database: its message names the ranges the node serves; the next host is tried as for any refusal (Turborel's RULES.md D3619) |
| 53100 | -918 | a login refused while the database waits for room under its STORAGE.MAX_BYTES: the next server is tried, and no round of the hosts made again for it; a statement's 53100, its files past the limit, keeps the connection |
| 25000, 25001, 25006 | | an invalid transaction state, given whole, the transaction active or not as the Error says |
| 25007 | -900 | a transaction over ranges whose branch on another range would change both definitions and rows: given whole, the transaction active or not as the Error says |
| 2200W | -301 | an XML value with no serialization, as an attribute standing alone, fetched |
| 24000 | -501 | a cursor opened that is open, or fetched, closed or deallocated that is not, or a statement deallocated whose cursor is open |
| 26000 | -921 | a statement executed that is deallocated, or unknown to the session, as after a reset |
| 28000 | -919 | a login or a ChangeUser refused, which ends the connection |
| 28000 | -919 | a user dropped mid-session, whose session the server closes, which ends the connection |
| 28T02 | -104 | a statement on a cluster node whose certificate binds it, or the node asked, to other ranges than the request's or CLUSTER.RANGES': given whole, the connection kept, never retried (Turborel's RULES.md D3720) |
| 40002 | -913 | a commit that failed a deferred constraint, the transaction rolled back |
| 40000, 40001 | | the transaction rolled back, a serialization failure 40001: no transaction is active after it, whatever the Error says, the connection kept, and the transaction never run again by the driver |
| TB911 | | a conflict with another transaction: the statement undone, the transaction still active, the statement never run again by the driver |
| TB918 | -918 | the server's memory budget, frames, iterations or statement limit spent: the statement's failure, `TRL_FAILED`, never taken as the driver's own memory not had |
| TB910, TB912, TB914, TB915, TB916 | | a misuse or defect, a transaction policy's refusal, a damaged table, a file not read or written, stored data failing its checks: each given whole, the connection kept |
| TBR01 | -920 | a replica that had not applied the log position REPLICATION.READ_AFTER names in time |
| TBR04 | -917 | a member removed from its replica group: its database serves nothing; the connection is lost, as the server is gone, and a pool of settings makes its next connection to the next host, sending that one nothing more ([Pools](../client/28-pools.md)) |
| TBS01 | -917 | a database whose store's directory a newer opener took: as TBR04 |

## The classes the server sends

| Class | Condition | Ends the connection |
|---|---|---|
| 00 | successful completion | |
| 01 | warning | |
| 02 | no data | |
| 07 | dynamic SQL error | |
| 08 | connection exception | yes, but 08003 |
| 09 | triggered action exception | |
| 0A | feature not supported | |
| 0D, 0F, 0N, 0W | invalid target type; locator exception; SQL/XML mapping error; prohibited statement during a trigger | |
| 10 | XQuery error | |
| 21 | cardinality violation | |
| 22 | data exception | |
| 23 | integrity constraint violation | |
| 24 | invalid cursor state | |
| 25 | invalid transaction state | |
| 26 | invalid SQL statement name | |
| 27 | triggered data change violation | |
| 28 | invalid authorization specification | of SQLCODE -919 |
| 2B, 2E, 2F, 2H | dependent privilege descriptors still exist; invalid connection name; SQL routine exception, and 2FF of SQL/MM's parts; invalid collation name | |
| 33 to 3F | invalid descriptor, cursor or condition names; cursor sensitivity, external routine and savepoint exceptions; ambiguous cursor name; invalid catalog or schema name | |
| 40 | transaction rollback; no transaction active after it | |
| 42 | syntax error or access rule violation, of a statement run directly or prepared alike | |
| 44 | WITH CHECK OPTION violation | |
| 54 | program limit exceeded | |
| TB | Turborel's own | TBS01 and TBR04 |

A failure's SQLCODE says the kind of exception, -103 a Syntax Rule
broken, -201 a constraint, -301 a data exception, -919 a connection
exception, as Turborel's Appendix A lists them.
