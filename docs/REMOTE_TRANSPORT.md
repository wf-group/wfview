# Remote Transport Plan

The current native radio protocols assume direct reachability between the
client/server and the radio side. That works on a LAN, but it requires inbound
port mappings for remote operation. The planned wfshare support should avoid
rewriting each commander by introducing a transport layer underneath the
existing protocol logic. wfshare is implemented over an Asterisk/IAX relay, but
that protocol detail should not be exposed in normal user-facing UI.

## Shape

Keep the Icom, Yaesu, and Kenwood commanders responsible for radio semantics:
command selection, rig file interpretation, queueing, parsing, and capability
handling. Put direct LAN/serial tunnelling and future wfshare routing behind a
common transport API.

The initial transport API is `RadioTransport` in `include/radiotransport.h`.
It separates payload type with `RadioTransportChannel` values such as
`Control`, `Civ`, `Cat`, `AudioRx`, `AudioTx`, and `Scope`. This matters
because Icom and Yaesu use several UDP-like channels, while Kenwood LAN is
currently closer to a TCP stream.

## Building with wfshare

wfshare is not compiled into wfview by default. To include it, pass
`CONFIG+=wfshare` to qmake:

```sh
qmake "CONFIG+=wfshare" ../wfview.pro
make -j
```

This adds the IAX sources (`iaxclientsession.cpp`, `iaxradiotransport.cpp`) and
defines `WFSHARE_SUPPORT`. With it, Settings › Radio Access offers wfshare as a
third connection type next to Serial (USB) and Network, with its settings in the
"wfshare Remote Station" group on the same page. Without it, that option and
group are hidden and wfshare stays off even if a saved
`Experimental/WfShareEnabled=true` setting is present. That saved value is kept
as it is, so switching back to a wfshare build turns the feature on again. The
settings keep their `Experimental/WfShare*` names while the feature is in
testing. Re-run qmake after changing `CONFIG`.

wfserver always builds with wfshare support (`wfserver.pro` defines
`WFSHARE_SUPPORT` unconditionally), so no extra flag is needed there.

## wfserver with a network radio

wfserver can use a radio that it reaches over the radio's own network interface
(for example an IC-705 on Wi-Fi) instead of a serial port, and serve it to
wfview clients and wfshare like a serial radio. `wfserver --setup` asks for it,
or set these per radio under `[Radios]`:

```ini
[Radios]
1\Connection=lan
1\LanAddress=192.168.1.50
1\LanControlPort=50001
1\LanSerialPort=50002
1\LanAudioPort=50003
1\LanScopePort=50004
1\LanUsername=radiouser
1\LanPassword=radiopassword
1\LanAdminLogin=false
```

`LanAdminLogin` (Kenwood only, default `false`) says whether `LanUsername` is
an administrator account on the radio (KNS settings); the login has to say
which, and the radio refuses a wrong claim. `Connection` defaults to `serial`. `LanSerialPort` is the radio's CI-V (Icom)
or CAT (Yaesu) port; `LanScopePort` is used by Yaesu only. Mixing network and
serial radios in one wfserver is not supported.

Control, scope and audio are passed on, to native wfview clients and to
wfshare. wfserver asks the radio for 16-bit PCM, 1 channel, 16 kHz audio
(for a Kenwood, VOIP mode 1, asked for once the radio is identified), and
plays nothing on the server. Its servers and wfshare treat that stream as the
radio's sound device (audio type `radioStreamAudio`,
`include/audiohandlerradiostream.h`): each converts it to the format its
client asked for, and converts the client's transmit audio back to the
radio's format, exactly as for a USB sound device. No audio devices need to be
set for a network radio.

Limits: the stream is mono, so both receivers of a dual-watch radio are not
available separately (wfshare's `audioMix` has nothing to choose from).
Network radios have been tried with Icom control only; Kenwood and Yaesu
network radios, and network audio for all makes, are untested.

## wfshare audio

wfshare audio travels in standard IAX voice frames: a full voice frame first
(and again on a format change or every 65.5 s, when the 16-bit timestamp
wraps), then mini frames, one per 20 ms of audio. CI-V and scope data stay in
IAX text frames. Voice frames are never retransmitted, so a lost packet costs
20 ms of audio and does not hold up control or scope data.

The audio format is agreed per call. The caller offers, best first:

| Format | IAX format bit | wfview codec |
|---|---|---|
| Opus | `1<<34` (`opus`) | Opus, 1 channel, 16 kHz |
| 16-bit linear, 16 kHz | `1<<15` (`slin16`) | LPCM 16-bit, 1 channel, 16 kHz |
| 16-bit linear, 8 kHz | `1<<6` (`slin`) | LPCM 16-bit, 1 channel, 8 kHz |
| µ-law | `1<<2` (`ulaw`) | µ-law, 1 channel, 8 kHz |

8 kHz `slin` is big-endian on the wire (Asterisk swaps it); wfview converts
it to and from its little-endian LPCM. `slin16` is sent as is. In `allow=`
lines the 8 kHz format is `slin`; `core show translation` labels it `slin8`.

Which formats are offered is a setting on each end, kept in the order above:

- wfview: *Audio formats* in the wfshare section of Radio Access (stored as
  `Experimental/WfShareAudioFormats`).
- wfserver: `WfShareAudioFormats` in the `[Server]` section, for example
  `WfShareAudioFormats=slin,ulaw`. Empty or missing means all four. The
  station logs the list at startup ("wfshare station audio formats").

wfshare audio is mono end to end. A station radio with 2-channel USB audio
(for example an IC-7610 in dual watch, main left and sub right) is mixed to
mono at the station, both receivers at half level; other wfview audio paths
still keep the left channel when they need mono. The client can ask for one
side instead: the Channel setting of wfview's RX audio processing (Left, Right,
Auto or Sum to Mono) is sent to the station during a call (`audioMix`, below),
and the station changes its mix without restarting the audio. Each call starts
with both. The setting does nothing on a mono radio.

The PBX's `allow=` lists still decide what each leg may use; the setting is
for leaving out a format that the PBX accepts but cannot carry (see below).

The answering side (the wfshare station, or wfserver in direct mode) keeps
the caller's preferred format if it supports it, so the PBX passes audio
through without transcoding; otherwise it picks its best common format, and
it rejects the call ("No common audio format") if there is none. The
microphone and the station's radio audio devices are opened in the agreed
format.

With a PBX in between, each call leg is negotiated separately, from the
peers' `allow=` lists. For Opus end to end, allow it on both the client's and
the station's peer, in the same order on both:

```ini
disallow=all
allow=opus
allow=slin16
allow=slin
allow=ulaw
```

On a PBX with only the standard 8 kHz codec modules, `slin` (better than
µ-law, 128 kbit/s each way) and `ulaw` are the formats to allow.

If the two legs end up with different formats, Asterisk transcodes between
them, which needs a codec module for each (`core show translation`); Opus
transcoding needs `codec_opus`. With `allow=ulaw` only, audio is µ-law at
8 kHz. The status line in wfview shows the agreed format.

`core show codecs audio` lists `opus` whenever Asterisk knows the format,
even without `codec_opus`; such a system cannot convert Opus at all. In
testing (Asterisk 22, AllStarLink 3), a call with Opus on both legs still
failed just after the station answered, because Asterisk needed 8 kHz PCM
on the call: wfview reports "IAX session hung up with cause code 16", and
the Asterisk console shows `Unable to find a codec translation path:
(slin) -> (opus)`. Install `codec_opus`, or leave `opus` out of both peers'
`allow=` lists. `slin16` likewise needs `codec_resample`.

Useful Asterisk console commands (open the console with `asterisk -rvvv`, or
run a single command from the shell with `asterisk -rx "<command>"`):

| Command | What it does |
|---|---|
| `iax2 reload` | Re-reads `iax.conf` and the files it `#include`s, after changing peers or `allow=` lists. Calls already up keep their format; reconnect to use the new one. |
| `dialplan reload` | Re-reads `extensions.conf` and its includes, after changing the wfshare context. |
| `core show codecs audio` | Lists the audio codecs Asterisk knows; check that `opus`, `slin16` and `ulaw` are there. |
| `core show translation` | Shows which formats Asterisk can convert between. Asterisk sometimes needs plain 8 kHz PCM (`slin8`) on a call even when both legs use the same format, so a format missing from this table may not work at all. For example, a PBX without `opus` or `slin16` here can only use 8 kHz formats such as `ulaw`. |
| `module show like codec` | Lists the loaded codec modules. `codec_opus` is needed for Opus and `codec_resample` for `slin16`; a module that is installed but not loaded can be loaded with `module load <name>.so` (and listed in `modules.conf` to keep it after a restart). |
| `iax2 show peer <name>` | Shows a peer's registration, address and codec list. |
| `iax2 show channels` | Shows the active IAX calls and the format on each leg. |

## wfshare Encapsulation

wfshare should encapsulate radio payloads as opaque channel frames. For
example, Icom CI-V bytes should be carried on the `Civ` channel and
Kenwood/Yaesu CAT bytes should be carried on `Cat`. The relay layer should not
parse, rewrite, or coalesce radio commands; it should only preserve ordering
for stream-like channels and packet boundaries for datagram-like channels.

Each message travels in one or more wfview transport frames
(`radioTransportFrame`, version 2), base64-encoded in IAX text frames with
the prefix `WFVIEW-DATA:`. IAX acknowledges, resends and orders text frames,
so frames arrive complete and in order, or the call ends.

### Transport frame (version 2)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `WFRT` |
| 4 | 1 | version, 2 |
| 5 | 1 | header length: 12 plus the extensions |
| 6 | 1 | flags: `0x01` more fragments follow, `0x02` continues an earlier fragment |
| 7 | 1 | channel (`RadioTransportChannel`: 1 CI-V, 2 CAT, 5 scope, 8 session) |
| 8 | 2 | sequence, big-endian, counts frames per channel |
| 10 | 2 | payload length, big-endian |
| 12 | … | header extensions: type (1 byte), length (1 byte), value |
| header length | … | payload |

Messages over 900 bytes are split into fragments, which keeps each UDP
datagram under about 1270 bytes. The receiver joins them per channel, up to
256 KiB, and discards a message with a missing fragment (`Encoder`,
`Reassembler`).

### Session messages

The session channel carries messages for wfshare itself, separate from the
radio's data (`wfShareProtocol`). Each message is a CBOR map with a `type`
string. When a call is up, the client sends `hello`; the station answers with
its own and only then sends radio data. The client sends hello again after 3
and 6 seconds if no answer came, in case the PBX lost it while joining the
call; a station that receives radio data before any hello answers too.

`hello` fields:

| Field | Type | Meaning |
|---|---|---|
| `protocol` | integer | session rules version, 2 |
| `role` | string | `client` or `station` |
| `software` | string | e.g. `wfview v3.0`, `wfserver v3.0` |
| `manufacturer` | string | `Icom`, `Kenwood` or `Yaesu`: the station's radio, or the make the client is set up for |
| `radio` | string | station only: the radio's model |
| `radioLink` | string | station only: how it reaches its radio, `serial`, `lan`, `wifi` or `wan` |
| `features` | array of strings | optional things this side understands; today `fragments` |
| `maxMessage` | integer | largest message it accepts, in bytes |

Both sides log the other's hello ("wfshare station: …", "wfshare client: …").
A client whose radio manufacturer setting differs from the station's
`manufacturer` hangs up with an error, so calling the wrong station does not
send one make's commands to another's radio. The station logs the mismatch.
Either side leaves the check out when the other sent no `manufacturer`.

The client sends the commands that suit the station's `radioLink`, as if it
were connected to the radio that way. Today that is a Kenwood or Yaesu scope
output setting: a radio on its network port refuses a request for USB scope
output. The station passes commands through unchanged. A client treats a
station that sends no `radioLink` as serial.

`audioMix` (client to station): `channel` is `left`, `right` or `sum`. The
client sends it after the station's hello and whenever the setting changes. A
station that does not know the message, or the channel, ignores it.

### Extending the protocol

The format is meant to grow without breaking older builds:

- **New kinds of data** get a new channel number. Receivers ignore channels
  they do not know.
- **New session messages** get a new `type`; **new fields** go into an
  existing message. Receivers ignore types and fields they do not know. Never
  change the meaning or type of an existing field.
- **Optional behaviour** is announced as a string in hello's `features`. Send
  something optional only if the other side listed it.
- **New per-frame information** goes in a header extension. Receivers skip
  extension types they do not know, unless the type has bit `0x80` set
  ("must understand"), in which case they drop the frame. Use that bit only
  when misreading the frame would be worse than losing it.
- **The version byte** changes only if the 12-byte fixed header must change.
  A peer with another version is reported clearly ("update both to the same
  wfview release") rather than misread.

`IaxRadioTransport` provides the current low-level Asterisk/IAX implementation
used by wfshare.

The client side places the configured Station ID in the IAX called-number
field. The server side can register a wfshare station from wfserver settings
under the `Server` group:

```ini
[Server]
WfShareEnabled=true
WfShareHost=pbx.wfshare.org
WfSharePort=4569
WfShareUsername=50001
WfSharePassword=secret
```

wfserver relays the radio's data to and from the client, and audio as
described in "wfshare audio" above:

- Icom: complete CI-V frames on the `Civ` channel; scope frames (command 0x27
  0x00) on `Scope`.
- Kenwood and Yaesu: CAT on the `Cat` channel, sent as everything received up
  to the last `;`. Kenwood scope data is CAT, so it travels on `Cat` too.
- Yaesu scope: the 4 KiB blocks read from the radio's SPI port go on `Scope`,
  at most five a second, since each is five fragments.

`Civ` and `Cat` are sent reliably; `Scope` is not, as the next frame replaces a
lost one. The station radio must be on a serial port. On the client, Kenwood
and Yaesu use the call as if it were that serial port (`WfShareRigPort`), so
their command code is the same as for a radio on USB.

This keeps the existing commanders usable with both direct and relayed
connections. The commander asks the transport to send CAT/CI-V/audio/scope
data, and the selected transport decides whether that means local TCP/UDP or a
wfshare relay frame through Asterisk.

## Implementation Stages

1. Add direct transport adapters that wrap the current `QTcpSocket` and
   `QUdpSocket` behavior without changing packet formats.
2. Move one low-risk path first, most likely Kenwood LAN control, because it is
   already stream oriented.
3. Add Icom/Yaesu adapters once the multi-channel datagram model has been
   proven.
4. Add a wfshare transport that presents the same channels to commanders while
   the Asterisk side handles NAT traversal and relay.
5. Move audio only after control traffic is stable. Audio format negotiation
   and jitter handling must remain explicit, not hidden in commander code.

## Constraints

The transport layer must not change rig capability detection or command
selection. It should report connection state and errors, but radio-specific
retries, command uniqueness, and parse rules stay in the existing commander and
queue code. Direct LAN must remain the default path so local operation is not
regressed while wfshare support is developed.
