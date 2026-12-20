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
```

`Connection` defaults to `serial`. `LanSerialPort` is the radio's CI-V (Icom)
or CAT (Yaesu) port; `LanScopePort` is used by Yaesu only. Mixing network and
serial radios in one wfserver is not supported.

Current limits: control and scope data are passed on. Audio support is
incomplete. wfserver's local audio devices are not used for a network radio,
and the radio's audio is not played on the server. wfshare does not pass the
audio on yet. Native wfview clients of an Icom server get the radio's receive
audio as wfserver receives it (16-bit PCM, 1 channel, 16 kHz), so it is only
right when the client asks for that format; transmit audio from clients is not
sent to the radio. Network radios have only been tried with Icom so far.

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
| 16-bit linear | `1<<15` (`slin16`) | LPCM 16-bit, 1 channel, 16 kHz |
| µ-law | `1<<2` (`ulaw`) | µ-law, 1 channel, 8 kHz |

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
allow=ulaw
```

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

The initial wfview payload frame is implemented in
`radioTransportFrame::encode()`/`decode()`. It carries a magic/version marker,
transport channel, sequence number, and opaque payload bytes. This is the frame
that should be carried inside the eventual relay call.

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

wfserver relays CI-V and scope frames to and from the radio, and audio as
described in "wfshare audio" above.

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
