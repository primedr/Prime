# Prime Networking User Guide

## Introduction

A Prime notification instance is a data store: packages are published on carriers and topics, delivered to receivers, and kept in history so any part of the application can read the current value of anything. Networking lets several stores — in other processes, on other machines — share chosen carriers, so a value published in one store appears in the others with the same header, in the same order.

Prime does not open sockets, pick ports, or encrypt anything. The application supplies the network as a **transport**, and optionally an **authenticator** that keeps other stores' frames out. Prime does the rest: framing, encoding, discovery, start-up synchronisation, ordering, duplicates, and reporting.

Nothing changes for an application that registers no transport. Sharing is opt-in per carrier, and the publishing API is the same.

**Key includes:**

```cpp
#include "prime_notification.h"         // notification, transports, carrier options
#include "prime_remote_transport.h"     // to write your own transport
#include "prime_hmac_authenticator.h"   // the ready-made authenticator
using namespace prime;
```

---

## How Sharing Works

- **Stores.** Each notification instance is a store. A store knows nothing about who is listening, locally or remotely: a sender publishes and Prime delivers.
- **Shared carriers.** A carrier registered with `carrier_options{true}` is shared: what is published on it in one store is delivered in every other store that shares a carrier of the same name. Other carriers never leave their store.
- **The transport.** Every package a store publishes goes through its transport. The default, `local_transport`, delivers locally exactly as Prime always has. A `remote_transport` delivers locally too, and also sends packages on shared carriers to the network and delivers packages arriving from it.
- **One order everywhere.** Packages carry a timestamp, the node that published them, and a number. History is kept in that order in every store, so all stores agree on what the current value is, whatever order packages arrive in.
- **Late arrivals.** A package older than the topic's current value — published while a store was offline, or delayed by the network — is still delivered, marked `late`, and stored in history in its place. It never becomes the current value.
- **Removing a value.** Publishing an empty package on a topic means "gone": it becomes the current value like any other.
- **History is the state.** A store joining late asks the oldest store for the last history entry of every topic on each shared carrier. A carrier without history is a stream of events, here as locally: it has nothing to pass on.

---

## Quick Start

Two stores sharing a carrier over the loopback transport that comes with Prime (it joins stores in one process; a real application writes its own transport, as shown later):

```cpp
auto hub = loopback_hub::create();

notification a, b;

for (notification* n : {&a, &b}) {
    n->carrier_register("game", carrier_options{true});   // shared
    n->carrier_register("ui");                            // local only
    n->history_active("game");                            // keep the state
}

auto net_a = hub->connect();
auto net_b = hub->connect();
a.transport_register(net_a);
b.transport_register(net_b);
net_a->open();                                            // a real transport calls opened() itself
net_b->open();

b.bind("game", "score", make_handle([](const package& pkg) {
    std::cout << "score " << pkg.content<int>() << " from " << pkg.header().origin << "\n";
}));

a.forward("game", "score", 42);    // reaches b
a.forward("ui", "cursor", 7);      // stays in a
```

The stores first find each other and synchronise (see Start-up: about 2 seconds with the default discovery window). A store publishing before then delivers locally at once, and its shared packages are sent as soon as it is synchronised.

Unregistering the transport returns the store to local delivery:

```cpp
a.transport_unregister(net_a);
```

---

## Transports

`prime::transport` is the base class for everything that carries packages. A notification instance always has exactly one current transport:

| Transport | What it does |
| --- | --- |
| `local_transport` | The default. Delivers in this store only. |
| `remote_transport` | Delivers in this store, and shares packages on shared carriers with other stores. An application derives from it. |

```cpp
bool transport_register   ( std::shared_ptr<transport> trans );
bool transport_unregister ( const std::shared_ptr<transport> &trans );
```

- `transport_register` replaces the local transport. It returns `false` if another transport is already registered, or if the transport refuses (a `remote_transport` refuses if its settings are invalid, or if Prime was built without networking).
- `transport_unregister` returns to the local transport. A remote transport announces that it is leaving, then stops.
- Both are safe while other threads publish: a publish already under way finishes on the transport it started with, and nothing is lost locally.
- Destroying a notification instance unregisters its transport first.
- Registering a transport also registers the local carrier `prime.status`, where sharing events are published.

A store with a remote transport registered still publishes on local carriers exactly as before. Each publish asks whether its carrier is shared, which costs a little (see Performance).

---

## Shared Carriers

```cpp
pn.carrier_register("game", carrier_options{true});
```

The option is fixed when the carrier is registered. A carrier registered as shared before a transport exists simply behaves as a local carrier until one is registered; what was published before is not sent later.

**What a shared package carries.** Packages on shared carriers have their header filled in so every store sees the same identity:

| Field | Meaning |
| --- | --- |
| `timestamp_us` | Microseconds since the Unix epoch, from the store's timestamper. |
| `timestamp` | The same time as text, as before. |
| `origin` | Node id of the store that published it (empty on local carriers). |
| `run` | A random number per process run, so a restarted store's packages are never confused with its earlier ones. |
| `id` | The package's number within that run. |
| `flags` | `pkg_flag::LATE` if older than the topic's current value when it arrived; `pkg_flag::SYNC_REPLY` if it came from start-up synchronisation. |

History is ordered by `(timestamp_us, origin, run, id)`. Two stores that hold the same packages hold them in the same order.

**Late arrivals.** A receiver can tell a late package from a current one:

```cpp
void on_position(const package& pkg) {
    if (pkg.header().has(pkg_flag::LATE))
        return;   // older than what we already show; history has it in its place
    move_marker(pkg.content<int>());
}
```

**The current value of every topic.** `history_last(car)` (no topic) returns the last history entry of every topic on a carrier. It is what a store offers peers that synchronise from it, and it is useful on its own:

```cpp
for (const auto& pkg : pn.history_last("game"))
    std::cout << pkg.header().topic << " = " << pkg.content<int>() << "\n";
```

---

## Writing a Transport

A transport connects a store to the network the application chooses: UDP, TCP, WebSocket, a message broker, a relay server, shared memory. Derive from `remote_transport` and provide three functions; report what the network does with four protected calls.

### A basic transport

UDP broadcast on the local network. This is illustrative: the socket helpers stand for the application's own code, and error handling is trimmed.

```cpp
// A basic transport: UDP broadcast on the local network (illustrative; error handling trimmed)
class udp_broadcast_transport : public prime::remote_transport
{
public:
    explicit udp_broadcast_transport(uint16_t port) : port_(port) {}

    void start()                                      // the application opens the network itself
    {
        sock_ = open_udp_broadcast_socket(port_);     // the app's own socket code
        reader_ = std::thread([this] { read_loop(); });
        opened();                                     // tell Prime the network is up
    }
    void stop() { closed(); close_socket(sock_); reader_.join(); }

protected:
    bool   send(const uint8_t* d, size_t n) noexcept override { return send_broadcast(sock_, port_, d, n); }
    size_t max_frame_size() const noexcept override { return 60'000; }
    bool   encrypted() const noexcept override { return false; }
    bool   ordered() const noexcept override { return false; }   // UDP can lose or reorder frames

private:
    void read_loop()
    {
        uint8_t buf[65536];
        while (auto n = receive_from(sock_, buf, sizeof buf))
            received(buf, n);                         // hand each frame to Prime
    }
    uint16_t port_; int sock_ = -1; std::thread reader_;
};

auto net = std::make_shared<udp_broadcast_transport>(47000);
net->settings().node_id = "kitchen-tablet";          // optional settings
pn.transport_register(net);   // replaces the default local transport
net->start();
```

### What Prime calls

| Function | Called from | Must |
| --- | --- | --- |
| `send(data, len)` | Prime's sharing thread | Send one whole frame, or queue it, without blocking. Return `false` if it can't be accepted now: Prime keeps the frame and tries again. |
| `max_frame_size()` | Prime's sharing thread | The largest frame `send` accepts. Larger packages are reported as `send_failed` / `too_large`. |
| `encrypted()` | Prime's sharing thread | Whether frames are encrypted on the wire. Reported in events only. |
| `ordered()` | — | Whether frames from one sender arrive whole and in the order sent (default `true`). Return `false` for UDP and similar. |

Each frame is a self-contained message. If the network is a byte stream (TCP, a serial line), the transport adds its own framing, such as a length prefix, and hands Prime one whole frame at a time.

### What the transport reports

| Call | When |
| --- | --- |
| `opened()` | The network is up. Prime announces the store, finds peers, synchronises, then sends. |
| `closed()` | The network is down. Prime keeps publishes and sends them when it reopens. |
| `received(data, len)` | One whole frame arrived. Prime copies it and returns at once. |
| `error(code, what)` | Something went wrong. Prime publishes it as a `transport_error` event. |

All four can be called from any thread and return quickly; Prime only queues the work. Reports made after the transport is unregistered are ignored.

Call `closed()` and `opened()` whenever the application's network really goes down and comes back — including when a mobile application goes to the background and its sockets are suspended. Reopening runs discovery and synchronisation again, so the store catches up on what it missed.

### Lifetime

The notification instance keeps the transport alive while it is registered. Unregister it (or destroy the notification instance) before tearing down the network the transport uses. The transport must not be registered with two notification instances at once.

### Settings

Settings are read when the transport is registered; change them before that.

| Field | Default | Meaning |
| --- | --- | --- |
| `node_id` | empty | This store's id. Empty means a random id each time sharing starts. Set it to a stable **device** id to recognise a store across restarts. It must be unique per store: not a user id, since one user may have several devices. Two stores using one id are reported as `node_conflict`. |
| `source` | `false` | This store is the session's source of truth (for example the host or game master's device). Other stores synchronise from a source first, whatever order they started in. See Start-up. |
| `encoding` | `frame_encoding::CBOR` | How frames this store sends are encoded: `CBOR` (compact binary) or `JSON` (readable text). Stores read both. |
| `queue_size` | 10,000 | Capacity of each sharing queue (incoming, outgoing, offline). When full, the oldest is dropped and reported. |
| `limits` | see below | Limits applied to every incoming frame. |
| `discovery_window_us` | 2 s | How long a store waits for peers when it opens before synchronising. Discovery continues afterwards. |
| `heartbeat_us` | 1 s | How often a store announces it is alive. |
| `peer_timeout_us` | 5 s | A peer not heard from for this long is dropped. Must be longer than the heartbeat. |
| `sync_timeout_us` | 5 s | How long to wait for a peer's synchronisation answer before asking the next. |
| `dedupe_us` | 10 min | How long package ids are remembered to drop duplicates. |

`limits` (`decode_limits`): `max_depth` 32, `max_string` 1 MiB, `max_items` 65,536 per array or map, `max_total_items` about a million in the whole frame, `max_total` 16 MiB. A frame larger than `max_total` is refused as `too_large` before it is copied; frames beyond the other limits are dropped as `decode_failed`. So a malformed or hostile frame can't exhaust memory.

`settings().valid()` reports whether the settings can be used; `transport_register` refuses invalid ones.

---

## Making a Transport More Secure

The UDP example is **open**: anyone on the network can read every frame, and anyone who can send to the port can inject frames. An authenticator (next section) stops injected frames being accepted, but nothing in Prime hides what is sent. That is the transport's job. In rough order of effort:

- **Use an encrypted connection.** TCP with TLS, or WebSocket over TLS (`wss://`), encrypts frames and stops them being changed in transit. Report `encrypted()` as `true`.
- **Check who you are talking to.** A TLS client must verify the server's certificate and host name; otherwise anyone in the middle can pose as the server. Never turn verification off outside a test.
- **Only let known devices in.** Mutual TLS gives every device its own certificate, and the server accepts only those it issued. A device can be shut out by revoking its certificate.
- **Keep the network private.** A VPN or private network keeps frames away from everyone else, and works with any transport, including the simple one above.
- **Use a relay that requires a login.** A server that every store connects to, after signing in, can decide who receives what and keeps devices from talking to each other directly.
- **Know what encryption doesn't hide.** Frame sizes and timing are still visible: someone watching can tell when stores are busy and roughly how much they send.

An authenticator and an encrypted transport work together: the transport hides frames and protects them in transit; the authenticator makes sure each frame came from a store holding the shared secret, whatever path it took.

---

## Writing an Authenticator

An authenticator is attached to a transport before it is registered. Prime asks it to sign every frame the store sends, and to verify every frame it receives; frames it doesn't accept are dropped and reported as `dropped` / `auth_failed`. It does not encrypt anything.

### A basic authenticator

```cpp
// A basic authenticator: a fixed shared tag (illustrative only, NOT secure)
class shared_tag_authenticator : public prime::authenticator
{
public:
    explicit shared_tag_authenticator(std::array<uint8_t, 8> tag) : tag_(tag) {}
    size_t code_size() const noexcept override { return tag_.size(); }
    bool sign(const uint8_t*, size_t, uint8_t* code) noexcept override
    { std::copy(tag_.begin(), tag_.end(), code); return true; }
    bool verify(const uint8_t*, size_t, const uint8_t* code) noexcept override
    { return std::equal(tag_.begin(), tag_.end(), code); }
private:
    std::array<uint8_t, 8> tag_;
};

net->authenticator(std::make_shared<shared_tag_authenticator>(my_tag));
```

| Function | Must |
| --- | --- |
| `code_size()` | The size of the code appended to every frame. Fixed. |
| `sign(frame, len, code)` | Write `code_size()` bytes for this frame. Return `false` to refuse to send it (reported as `send_failed` / `auth_refused`). |
| `verify(frame, len, code)` | Return `true` to accept the frame. |

Both are called on Prime's sharing thread and must not throw.

This example only stops two applications' networks being mixed up by accident. The tag is the same on every frame, so anyone who sees one frame can copy the tag onto frames of their own.

---

## Making an Authenticator More Secure

**Use `hmac_authenticator`.** It is ready to use:

```cpp
net->authenticator(std::make_shared<hmac_authenticator>(token));
```

Every store that should trust the others is given the same token. The token is turned into a 32-byte key once, with PBKDF2-HMAC-SHA256 and 200,000 iterations (about 0.3 s on a desktop, by design), and each frame is signed with HMAC-SHA256, truncated to 16 bytes. The code depends on each frame's contents, so someone who sees a frame can't put its code on a frame of their own, and can't work out the token from it. Codes are compared in constant time. The token is never sent, never logged, and wiped from memory once the key is made.

**Use a long random token.** Someone who captures a frame can try guesses offline; key derivation makes each guess slow, but a short or predictable token is still found quickly. Use at least 32 random bytes from the operating system's secure random source, written out as text:

```sh
openssl rand -base64 32
```

Keep it out of source code and logs: give it to the application through its configuration, a key store, or its login.

**Why key derivation and constant-time comparison matter.** Key derivation makes every guess at the token expensive. Constant-time comparison stops an attacker learning how many bytes of a forged code were right from how long a rejection took.

**Know which device sent a frame.** With a shared token, every store can sign as any other. To prove which device sent a frame, give each device its own key or a signing key pair (for example Ed25519), with the device id in the frame, and write an authenticator that verifies against the sender's key.

**Combine with an encrypted transport.** An authenticator proves frames came from a trusted store; it doesn't hide them. Use both when frame contents must be private.

---

## Start-up

When a remote transport opens, the store joins the other stores sharing with it.

**Discovery.** The store announces itself with its node id and start time, and every store that hears it replies. After `discovery_window_us` (2 s by default) it moves on; if nobody replied, it is the first. Discovery continues for as long as sharing runs: a store keeps answering announcements and adds any store it hears from later — a late reply, a heartbeat, a new store announcing itself.

**Synchronisation.** Each shared carrier then asks a store for the current value of every topic, telling it the newest timestamp it already holds for each. It asks a **source of truth** first (a store whose transport has `settings().source` set), then the **oldest** store (earliest start time, then node id). If several stores are sources, the oldest of them is asked first. The store asked sends only what is newer, from its history, as ordinary packages flagged `SYNC_REPLY`, followed by a completion message; if its transport is busy, the replies wait and are retried, and the completion is only sent after the last of them. A store with nothing to offer — it doesn't share the carrier, keeps no history for it, or holds nothing yet — says so, and the next is asked. A store that doesn't answer within `sync_timeout_us` is passed over. If no store has anything, the carrier is synchronised from no one; it tries again when another store is found, and, if a store didn't answer in time, again after a while (from `sync_timeout_us`, doubling, at most a minute) for as long as other stores are known.

**Source of truth.** Mark the store that should define the session's state, such as the host's device, before registering its transport:

```cpp
net->settings().source = true;
pn.transport_register(net);
```

A source found after start-up — a host that joins or restarts later — is asked for anything newer than what each carrier holds. Being a source only decides where synchronisation pulls from: packages published by any store are still ordered by timestamp, so a newer value from another store still becomes current. A source synchronises from the others like any store, so a restarted host catches up before it publishes.

**Publishes wait for synchronisation.** While a carrier synchronises, what the store publishes on it is delivered locally at once and sent when synchronisation finishes. Packages from other stores keep arriving meanwhile and merge by timestamp.

**Carriers shared later.** A carrier registered as shared after start-up synchronises on its own.

**Peers.** `remote_transport::peers()` lists the stores currently known:

```cpp
for (const peer_info& p : net->peers())
    std::cout << p.node << (p.source ? " (source)" : "") << " started " << p.start_us
              << " last heard " << p.last_heard_us << "\n";
```

The list is informative only: a sender never needs it.

**Heartbeats and leaving.** Every store sends a heartbeat each `heartbeat_us`. A store not heard from for `peer_timeout_us` is dropped. A store whose transport is unregistered announces it is leaving and is removed at once.

**Reconnecting and restarting.** When a transport reopens, discovery and synchronisation run again, and the store receives only what is newer than what it holds. Stores keep no saved state: a restarted store starts empty and synchronises like a new one — including the values it published itself before restarting, which other stores hold — and other stores see its new start time.

**Limits.**

- Synchronisation is one-way. Values that only a group of stores held while cut off from the oldest store are not pulled into it when they reconnect, though packages those stores publish afterwards are shared as usual.
- A synchronisation request lists every topic held on the carrier, so a carrier with very many topics can produce a request larger than the transport's `max_frame_size()`. Split such data over several carriers.
- On a transport that isn't `ordered()`, some synchronised values may arrive just after synchronisation finishes; they are delivered and merged as usual.

---

## Taking Delivery on Your Own Thread

Receivers run on Prime's threads: `forward` delivers in the publishing thread, and `dispatch` and packages from other stores are delivered on each carrier's own thread. Applications whose UI or engine may only be touched from one thread take delivery on that thread in one of three ways.

**1. Read current values when you need them.** History is a thread-safe store; a render loop can read it each frame without binding at all:

```cpp
void Hud::update() {   // the UI thread, every frame
    if (auto score = pn.history_last("game", "score"))
        score_label.set(score->content<int>());
}
```

**2. Queue packages for your own loop.** A receiver puts packages into a `prime::queue`; the main loop drains it:

```cpp
struct inbox : public prime::receiver {
    prime::queue<package> packages;

    ~inbox() { unbind_all(); }                       // before the queue goes
    void on_package(const package& pkg) { packages.push(pkg); }
};

inbox in;
pn.bind("game", "score", make_handle(&inbox::on_package, in));

void main_loop_tick() {
    while (!in.packages.empty())
        apply(in.packages.front());                  // front() removes the package
}
```

**3. Hand the package to the framework's main thread.** Most frameworks have a call that runs a function later on the main thread: queued signals in Qt, `dispatch_async` to the main queue on Apple platforms, `PostMessage` on Windows, or a game engine's deferred call. Call it from the receiver with a copy of the package.

---

## Payload Types

Packages on shared carriers carry their payload as bytes on the wire, so each payload type needs a **codec**. Built in: `bool`, the fixed-width integers (and `long`, `long long` and their unsigned forms), `float`, `double`, `std::string`, `std::vector<uint8_t>` and `prime::value`.

A package whose type has no codec is delivered locally and reported as `send_failed` / `no_codec`. A frame whose type the receiving store doesn't know is dropped as `no_codec`.

Add your own types once, at start-up, in every store:

```cpp
struct position { double x, y; };

codec_registry::instance().add<position>("app.position", 1,
    [](const position& p) {
        return value(value::map_t{ {"x", value(p.x)}, {"y", value(p.y)} });
    },
    [](const value& v, uint32_t /*version*/) -> std::optional<position> {
        auto x = v.find("x"); auto y = v.find("y");
        if (!x || !y || !x->get_real() || !y->get_real()) return std::nullopt;
        return position{ *x->get_real(), *y->get_real() };
    });
```

The wire name identifies the type between builds and machines; keep it stable. Raise the version when the encoding changes, and accept older versions in `decode`. `prime::value` and its encodings are described in `core/docs/Prime_Value_User_Guide.md`.

---

## Timestamps and Clocks

Every package is stamped by the store's **timestamper**, the system clock by default. An application whose clocks can't be trusted to agree can supply its own, for example one corrected against a time server:

```cpp
class server_clock : public prime::timestamper {
public:
    uint64_t now_us() noexcept override { return system_now_us() + offset_us_.load(); }
    std::atomic<int64_t> offset_us_{0};   // updated by the application
};

pn.timestamper_register(std::make_shared<server_clock>());
pn.timestamper_unregister();              // back to the system clock
```

Prime never lets timestamps go backwards in one store, even if the clock does. Prime's own timers (the discovery window, heartbeats, timeouts) run on a steady clock, so a timestamper whose time jumps doesn't stall or hurry them. On shared carriers it also applies a **hybrid logical clock**: a package is never stamped earlier than the newest one already seen on its carrier. So a reply always sorts after the package it answers, even when the replying store's clock is behind.

---

## Events

Sharing reports what happens on the local carrier `prime.status`. Every event's payload is a `prime::value` map:

```cpp
pn.bind("prime.status", "peer_joined", make_handle([](const package& pkg) {
    const value& details = pkg.content<value>();
    std::cout << "joined: " << details.find("node")->as_string() << "\n";
}));
```

| Topic | Details |
| --- | --- |
| `transport_opened` | `encrypted` |
| `transport_closed` | — |
| `transport_error` | `code`, `what` |
| `discovery_started`, `discovery_finished` | `peers` (number known) |
| `peer_joined` | `node`, `start`, `source` (also raised when a store restarts with the same node id) |
| `node_conflict` | `node`: another store is using this store's node id (raised once per other store) |
| `peer_left`, `peer_dropped` | `node`, `start` |
| `sync_started` | `carrier`, `from` (the store asked) |
| `sync_finished` | `carrier`, `from` (empty if no one), `received` (values received) |
| `dropped` | `reason`, sometimes `carrier`: an incoming frame or package was refused |
| `send_failed` | `reason`, `carrier`, `topic`: a package couldn't be sent |
| `offline_queue_full` | `dropped`: the oldest held package was discarded |

Events never contain tokens or keys.

---

## Troubleshooting

**`dropped` reasons** (incoming):

| Reason | Meaning and what to check |
| --- | --- |
| `auth_failed` | The frame's code was missing or wrong. Do both stores have the same authenticator and token? Is one store without an authenticator? |
| `bad_prefix` | Not a Prime frame, or a newer format version. Is something else using the same port or channel? Are all stores built from compatible versions? |
| `unknown_encoding` | An encoding this store doesn't know (a newer version). |
| `decode_failed` | Malformed, truncated, beyond the decode limits, or missing required fields. Does the transport deliver whole frames? Are the limits too tight for your payloads? |
| `no_codec` | The payload's type has no codec here. Register the same codecs in every store. |
| `not_shared` | The carrier isn't registered as shared in this store. Register it with `carrier_options{true}`. |
| `duplicate` | The same package arrived twice (normal on networks that duplicate frames). |
| `queue_full` | Incoming frames arrived faster than the store handles them, or replies to a synchronisation request didn't fit in the queue (the requester asks again). Raise `queue_size`, or publish less in bursts. |
| `too_large` | A frame larger than `limits.max_total` was refused before it was copied. |
| `bad_link` | A malformed start-up message. |

**`send_failed` reasons** (outgoing):

| Reason | Meaning and what to check |
| --- | --- |
| `no_codec` | Add a codec for the payload's type. |
| `too_large` | The frame is larger than `max_frame_size()`. Send less per package, or use a transport that takes larger frames. |
| `auth_refused` | The authenticator's `sign` returned `false`. |

**`node_conflict`.** Two stores are using the same node id, so they ignore each other's start-up messages. Give each device its own id.

**Stores don't see each other.** Is the transport reporting `opened()`? Are `received` frames reaching Prime (watch for `dropped` events)? Do both stores use the same authenticator?

**A joining store doesn't get current values.** The stores it synchronises from must keep history on that carrier (`history_active`); without history there is nothing to pass on.

**Publishes from a store don't appear elsewhere for a while.** A store holds a carrier's publishes until that carrier has synchronised: after the discovery window, and after the oldest store answers.

---

## Performance

Measured with `prime_notification_network_performance` (Release build, desktop virtual machine, loopback transport, so it measures Prime's own work rather than a network):

| Measure | Result |
| --- | --- |
| Throughput, burst of 50,000 small packages | about 21,600 a second |
| Latency at a steady pace, publish to remote receiver | p50 about 190 µs, p99 about 370 µs |
| Local carrier, no transport registered | unchanged from before networking |
| Local carrier, remote transport registered | about 5–7 % slower per `forward` |

A burst larger than `queue_size` loses the oldest packages, each reported. Raise `queue_size` for applications that publish in large bursts.

---

## Receivers and Object Lifetime

A class derived from `prime::receiver` has its bindings removed when it is destroyed — but C++ destroys the derived class's own members first, and only then runs `~receiver()`. In between, Prime's threads can still call the receiver, which then touches members that no longer exist. With sharing, packages and events arrive on Prime's threads at any time, so this matters. Call `unbind_all()` first in your own destructor:

```cpp
struct scoreboard : public prime::receiver {
    ~scoreboard() { unbind_all(); }      // before scores_ is destroyed
    void on_score(const package& pkg) { scores_.push_back(pkg.content<int>()); }
    std::vector<int> scores_;
};
```

---

## Building Without Networking

Networking is built by default. Configure with `-DPRIME_NETWORKING=OFF` to leave it out: carriers can still be registered as shared and behave as local carriers, `remote_transport` refuses to register, and the network examples aren't built.

---

## Examples

| Example | Shows |
| --- | --- |
| `prime_notification_network_basic` | Two stores: a shared and a local carrier, identical headers, history in both. |
| `prime_notification_network_startup` | A first store, a joiner and a late joiner: discovery, synchronisation from the oldest store, `peers()`, events, leaving. |
| `prime_notification_network_reconnect` | The offline queue, a late arrival, catching up after reopening, both stores converging. |
| `prime_notification_network_auth` | The basic authenticator above, then `hmac_authenticator` with a store holding the wrong token. |
| `prime_notification_network_performance` | Throughput, latency, and the local cost of a registered transport. |

The scenarios are also checked in `notification/unit_tests/prime_network_examples_test.cpp`.
