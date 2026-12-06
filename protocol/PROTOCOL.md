# Palm Companion protocol — v2

Line-based text protocol between the Android companion app ("phone") and the Palm app ("Palm").
`vectors.txt` is the executable part of this spec: both implementations must pass it.

## Transports

The same line format travels over two transports.

| Transport | Direction | When | Purpose |
| --- | --- | --- | --- |
| Bluetooth SPP (RFCOMM, UUID `00001101-0000-1000-8000-00805f9b34fb`) | both | Palm app in the foreground | live session: state, replies, call control |
| OBEX Object Push | phone → Palm | Palm asleep or app closed | wake-up delivery of new notifications |

- SPP: the **phone is the server**, the Palm connects as client (Palm BtLib sockets only live while the app runs).
- OBEX: the phone pushes one object holding one or more protocol lines. The Palm app receives it through the Exchange Manager, stores it, and alerts the user. *Object name and type: defined in phase 3/4.*
- Palm → phone always goes over SPP: Android has no silent OBEX receive.

## Bytes and characters

- Text bytes on the wire use the **Palm character set**. Assumed Windows-1252 until the phase 0 test confirms it. The phone converts, transliterates (emoji, characters with no Palm equivalent) and truncates; the Palm never converts.
- Byte `0x00` is forbidden anywhere in a line (the Palm stores fields as C strings). A raw CR (`0x0D`) is forbidden too: it must be escaped, which keeps the escaped form unique.

## Framing

- One message per line. A line ends with LF (`0x0A`). No CR.
- A line is at most **1024 bytes including the LF** (1023 bytes of content).
- An empty line is a keepalive: ignored.
- Fields are separated by TAB (`0x09`). Field 0 is the message type. At most **10 fields** per line.
- Inside a field, exactly four bytes are escaped with a backslash:

| Byte | Escaped as |
| --- | --- |
| `\` (`0x5C`) | `\\` |
| TAB (`0x09`) | `\t` |
| LF (`0x0A`) | `\n` |
| CR (`0x0D`) | `\r` |

  Every other byte is written as is. A backslash followed by anything else, or ending a field, is an error. The escaped form is unique: writing back a parsed line gives the same bytes.

### Parse errors

Checked in this order; the first that applies is reported. The receiver drops the line and goes on.

| Code | Condition |
| --- | --- |
| `empty` | zero-length line (keepalive, not really an error: ignore silently) |
| `too_long` | content longer than 1023 bytes |
| `bad_byte` | contains `0x00` or a raw CR |
| `too_many_fields` | more than 10 fields |
| `bad_escape` | backslash not followed by one of `\ t n r` |
| `bad_type` | field 0 empty or not only `A`–`Z` and `_` |
| `arity` | known type with the wrong number of fields |

Unknown types with a valid shape are **not** errors: they parse, and the receiver ignores them. This is how later versions add messages.

## Field types

- `uint`: decimal ASCII, `0`–`4294967295`, no sign, no leading zero (except `0` itself).
- `int`: `-2147483648`–`2147483647`, optional leading `-`, no leading zero, no `-0`.
- `text`: any bytes (escaped as above).
- `time`: `uint`, seconds since 1970-01-01 UTC.

Notification ids are `uint`s assigned by the phone; the phone keeps the mapping to Android notification keys.

## Messages

Field counts include the type.

| Type | Fields | Dir | Meaning |
| --- | --- | --- | --- |
| `HELLO` | `version:uint` `device:text` `last_event:uint` | both | opens a session. `version` = 2 (2 added `NOTIF`'s `thread`). `last_event` is reserved for v2 history catch-up: send `0`, ignore on receipt. |
| `TIME` | `now:time` `tz_offset_min:int` | phone → Palm | phone clock and its UTC offset in minutes |
| `NOTIF` | `id:uint` `app:text` `conversation:text` `sender:text` `posted:time` `flags:text` `thread:uint` `body:text` | phone → Palm | create or replace notification `id`. `flags` holds letters: `r` = quick reply possible, `m` = the phone owner's own message (a reply, shown as sent, never alerts). Unknown letters are ignored. `thread`: the conversation's stable id (an opaque hash of the app's conversation shortcut; the title may change, the id does not), `0` if the app gives none: the Palm then groups by app and conversation (or sender). |
| `NOTIF_DEL` | `id:uint` | phone → Palm | notification gone from the phone |
| `REPLY` | `seq:uint` `id:uint` `body:text` | Palm → phone | quick reply to notification `id` |
| `DISMISS` | `seq:uint` `id:uint` | Palm → phone | dismiss notification `id` on the phone |
| `CALL` | `state:text` `name:text` `number:text` | phone → Palm | `state` is `ring`, `active` or `idle` |
| `CALL_ACT` | `seq:uint` `action:text` | Palm → phone | `answer`, `reject` or `hangup` |
| `ACK` | `seq:uint` | phone → Palm | the Palm action `seq` was carried out (or definitively refused) |
| `STATE_END` | — | phone → Palm | end of the state dump that follows `HELLO` |

`CAL_*` messages are reserved for the calendar sync (phase 6).

## Session (SPP)

1. The Palm connects and sends `HELLO`.
2. The phone answers `HELLO`, then sends the full current state: `TIME`, one `NOTIF` per active notification, `CALL` if a call is in progress, then `STATE_END`.
3. The Palm then resends every action (`REPLY`, `DISMISS`, `CALL_ACT`) not yet acknowledged.
4. Both sides then send messages as events happen.

Rules:

- The phone is the source of truth. A `NOTIF` for a known `id` replaces it. A notification the Palm knows but that is absent from the state dump (between `HELLO` and `STATE_END`) is no longer active on the phone (the Palm keeps it in its history, marked as handled).
- Palm actions carry a `seq` that increases by one per action and is kept across app launches. The Palm keeps an action until its `ACK`; the phone remembers, **per Palm** (Bluetooth address), the highest `seq` it carried out and treats any `seq` up to it as already done, acknowledging it again.
- A Palm that has lost its counter (reinstall, reset) restarts it from the `now` of the phone's `TIME`, not from its own clock (a reset Palm clock can be years behind). Until it gets a `TIME`, it queues new actions unnumbered.
- The phone never reuses a notification `id`, across restarts included: the Palm keys its history on it.
- A messaging notification gives one `NOTIF` per message, each with its own `id`; they share `conversation`. A message that the phone notification drops while the conversation stays unread keeps its `id` and stays active until the whole notification goes.
- `HELLO` with a different `version`: the receiver shows an error and closes the link.

## Limits accepted in v1

- No catch-up of notifications that came and went while the Palm was unreachable (`last_event` reserved for v2).
- Text truncation is the phone's job: a `NOTIF` must fit in 1023 bytes once escaped.
