# SDN pass: real application traffic through heimdall's egress / allowlist policy

Measured 2027-01-01 on `detsim-box` (Linux 6.18.60-instabox x86_64, 4 vCPU, no KVM),
against **heimdall `8f54a91`** and **world-balance `8cf9925`** (the commit after the `v1.0.0`
tag `509c999`). Two questions, one experiment set:

1. Does the heimdall SDN sandbox's egress-intercept / allowlist policy do what it says on real
   application traffic (nginx + curl HTTP, DNS, TLS, Redis client) — allowed flows pass, denied
   flows blocked?
2. Is the SDN path itself deterministic enough to put under world-balance (`wb run`)?

The stack under test was the real `egressd` binary built from heimdall main and the real
`sdnbin --mode sandboxd` netns substrate — not mocks. Only the "internet" and the lab DNS zone
are local, in a netns (`wbapp-up`), and the nft redirect rules mirror heimdall's
`buildNft()` in `sdn/main.cpp` (ports remapped to 16000/15353 to avoid colliding with an
existing egressd on the host).

## Lab topology

```
netns wbapp-ep (10.99.0.2)  --veth-->  host: nft wbapp preroute
    TCP 53 / UDP 53        -> :15353  (egressd DNS, allowlist-bound answers)
    TCP 80,443             -> :16000  (egressd L7 proxy: Host / SNI + DNS binding)
  host: table ip wbapp fwdfilter  drops any other forwarded packet from 10.99.0.2
                                        |
                                        v
netns wbapp-up ("upstream internet"): 198.51.100.10
    nginx :80  (web.lab.test, post.lab.test; /submit -> echo app)
    nginx :443 (tls.lab.test, CA-signed SAN *.lab.test)
    redis-server :6379
  198.51.100.11: nginx :80, redis-server :6379 (unlisted server)
```

Allowlist for sandbox `10.99.0.2`:

```json
{"host":"web.lab.test","ports":[80]}, {"host":"post.lab.test","ports":[80]},
{"host":"tls.lab.test","ports":[443]}, {"host":"bind.lab.test","ports":[80]},
{"host":"redis.lab.test","ports":[6379]}
```

`deny.lab.test` exists in the DNS zone (A `198.51.100.10`) but is **not** allowlisted.

### Commands (single host, as root)

```sh
# build the two heimdall binaries from 8f54a91
cd heimdall && CGO_ENABLED=0 go build -ldflags='-s -w' -o /data/home/wbapps/egressd .
cd heimdall/sdn && GOTOOLCHAIN=local GOFLAGS=-mod=mod go build -o /data/home/wbapps/sdnbin .

# nft sandbox redirect (the same shape as heimdall's table ip sdn preroute/fwdfilter)
nft -f /data/home/wbapps/wbapp.nft
# netns wbapp-ep = sandbox; netns wbapp-up = upstream nginx+redis; egressd on :16000/:15353
bash /data/home/wbapps/setup.sh
ip netns exec wbapp-ep bash /data/home/wbapps/run_cases.sh
curl -s http://127.0.0.1:18080/decisions
curl -s http://127.0.0.1:18080/dns_decisions
```

`wbapp.nft`:

```nft
table ip wbapp {
  chain preroute {
    type nat hook prerouting priority dstnat; policy accept;
    iifname "wbapp-h" ip saddr 10.99.0.2 meta l4proto udp udp dport 53 redirect to :15353
    iifname "wbapp-h" ip saddr 10.99.0.2 meta l4proto tcp tcp dport 53 redirect to :15353
    iifname "wbapp-h" ip saddr 10.99.0.2 meta l4proto tcp tcp dport { 80, 443 } redirect to :16000
  }
  chain fwdfilter {
    type filter hook forward priority filter; policy accept;
    ct state established,related accept
    ip saddr 10.99.0.2 counter drop
  }
}
```

## 1. Egress-intercept policy: results

Each row is a real client binary running inside `wbapp-ep`; the deny side is quoted from the
egressd decision log where one exists.

| # | Real traffic | Observed | egressd decision |
|---|---|---|---|
| 1 | DNS A `web.lab.test` (libc resolver via `curl`/python) | `198.51.100.10`, NOERROR | `allow zone` |
| 2 | DNS A `deny.lab.test` (in zone, not allowlisted) | `NXDOMAIN` (`socket.gaierror -2`) | `deny not_allowlisted` |
| 3 | `curl http://web.lab.test/` (GET) | `200`, `nginx: hello from 198.51.100.10` | `allow dns+host_binding` |
| 4 | `curl -X POST --data-binary @payload http://post.lab.test/submit` | `201 {"received": 28, "path": "/submit"}`, nginx access log `POST /submit 201`, body file matches `payload-from-curl-2027-01-01` | `allow dns+host_binding` |
| 5 | `curl --resolve deny.lab.test:80:198.51.100.10 -H 'Host: deny.lab.test' http://deny.lab.test/` (DNS bypass, Host spoof) | `403`, body `egress_default_deny` | `deny host_or_port_not_allowlisted` |
| 6 | `curl --resolve bind.lab.test:80:198.51.100.10 -H 'Host: bind.lab.test'` **before** any DNS query | `403`, body `egress_default_deny` | `deny no_dns_binding` |
| 6b | same request **after** DNS query for `bind.lab.test` | `200` | `allow dns+host_binding` |
| 7 | `curl --cacert ca.pem https://tls.lab.test/` | `200`, `nginx-tls: hello via SNI allowlist` | `allow dns+host_binding` |
| 8 | TLS with unlisted SNI (`--resolve deny.lab.test:443:198.51.100.10`) | curl exit 35, `tls alert handshake failure` | `deny host_or_port_not_allowlisted` |
| 9 | TLS with no SNI (`curl -k https://198.51.100.10/`) | curl exit 35, `tls alert handshake failure` | `deny no_sni` |
| 10 | `redis-cli -h redis.lab.test -p 6379 PING` (host **is** allowlisted on port 6379) | `timeout`, rc=124; DNS answered `198.51.100.10` | **no egressd decision** (port 6379 never reaches egressd) |
| 11 | `redis-cli -h 198.51.100.10 -p 6379 PING` (direct IP, same port) | `timeout`, rc=124 | none |

The DNS path returned NOERROR for `redis.lab.test` (the allowlist check is
`hostAllowedForAnyPort`) and then :6379 died in `fwdfilter` because only TCP 80/443 are
redirected to egressd. That is a real gap, listed below.

## 2. Sandbox-service netns allowlist: results

`tests/sdn_virtax_sandbox.py`-style service (`sdnbin --mode controller` :8090 +
`sdnbin --mode sandboxd` :8095) with a netns substrate session. Intent:

```json
{"tenants":["acme"],"segments":{"acme":{"base":30,"vni":200}},
 "reachability":[],"services":[],
 "egress":{"acme":[{"host":"198.51.100.10","ports":[6379]}]},"backend":"nftables"}
```

Compiled policy returned by `POST /sandboxes` (`substrate: netns`):

```
allow 10.210.30.0/24
allow 198.51.100.10/32 tcp 6379
deny 0.0.0.0/0
```

Task inside the sandbox netns (`sbx-sdn-sbx-1-...`, 10.231.120.2):

| Traffic | Observed |
|---|---|
| `redis-cli -h 198.51.100.10 -p 6379 PING` (allowed IP+port) | `PONG`, rc=0 |
| `redis-cli -h 198.51.100.11 -p 6379 PING` (unlisted IP) | timeout, rc=124 |
| `redis-cli -h 198.51.100.10 -p 6380 PING` (unlisted port) | timeout, rc=124 |
| `curl -m 3 http://198.51.100.10/` (HTTP not allowed) | timeout, rc=28 |

`GET /sandboxes/<id>/observe` reads back the live chain:

```nft
table ip sdn_sbx {
  chain out {
    type filter hook output priority filter - 10; policy drop;
    oif "lo" accept
    ct state established,related accept
    ip daddr 10.210.30.0/24 accept
    ip daddr 198.51.100.10 tcp dport 6379 accept
  }
}
```

So the same real Redis client is: **blocked** on the egress-intercept path (80/443 only),
**allowed** on the sandbox-service netns path when the rule names the IP literal + port.

## 3. Is the SDN path deterministic under world-balance?

Built world-balance `8cf9925` with FTLC 0.4.22 on the same host and ran `wb run --seed 7`.

| Target (all run on detsim-box) | wb result |
|---|---|
| `wb doctor` self-test | `MATCH events=27 hash=ad34a77a6e6aff10` |
| `wb run --seed 7 -- nft list table ip wbapp` (root, policy read) | `MATCH events=290 hash=43d5aa497442da3e exit=0` |
| `wb run --seed 7 -- redis-cli -h 198.51.100.10 -p 6379 PING` inside the netns sandbox | `MATCH events=196 hash=23eae4f7bd1cb6a3 exit=0` |
| `wb run --seed 7 -- curl -sS -m 8 http://web.lab.test/` inside the overlay sandbox | **`DIVERGED`** — rep1 519 events `cf4f4ec3c92e008c`, rep2 518 events `a279161dd361efaa`, both exit 0 |
| `wb run --seed 7 -- curl --cacert ca.pem https://tls.lab.test/` inside the overlay sandbox | **`DIVERGED`** — 630 events both, `4d8f1b544b93d060` vs `9d6b678d72f333c7`, **exit 60 both** (TLS cert not valid under wb's virtual clock) |

The HTTP divergence (`trace.rep1` vs `trace.rep2`, first difference at seq 378):

```
378|connect|fd=4 addrlen=110 addr=b91f97e2e8065cc8|-2   (rep1)
378|connect|fd=4 addrlen=110 addr=59171ee58e173eff|-2   (rep2)
429|clone3|...|169296                                   (rep1)
429|clone3|...|169302                                   (rep2)
```

79 trace lines differ. The differences are (a) the hashed sockaddr of curl's AF_UNIX
nscd probe (return `-2`, not the SDN connection), (b) `clone3` return values (thread
PID) and the futex/`clock_gettime` interleaving of curl's async resolver thread; the HTTP
response payload hash (`write ... data=06c027caae291b2f`) and the DNS answer hash were
identical. The TLS run also diverged at the same connect event and both runs exit 60:
wb pins `time` to `1700000000` (2023-11-14), which is before the lab cert's NotBefore.

**Verdict.** The SDN path is only *partly* testable under world-balance:

- Testable: a single-threaded, static-reply L4 flow through the sandbox-service allowlist
  (`redis-cli PING` → `MATCH`), and the netlink policy read (`nft list` → `MATCH`). These make
  good wb checks for "the compiled rule is installed and the allowed flow still works".
- Not testable as a whole: the L7 egress-intercept data path. `wb`'s determinism contract is a
  single process's syscall trace; the SDN path spans the kernel nftables/conntrack/veth path
  (outside the trace), the multi-threaded Go `egressd` (wall-clock DNS-binding TTLs, goroutine
  scheduling, no exit path to trace), and live HTTP/TLS responses. Even tracing only the
  client, curl's resolver thread and TLS certificate validity break the trace. `DET-1` in
  `docs/spec.md` already excludes real external network, and `IO-1` covers loopback/replayed
  network only; the current `net.*` fault model is syscall-boundary only.

A useful split for a follow-up: put the *policy compiler* (intent → nft + egressd config) under
wb as a pure Go unit test binary, and keep the live data path as integration tests outside wb.

## 4. Heimdall gaps hit

1. **Non-80/443 egress allowlist rules are accepted, resolve in DNS, and then silently time
   out.** `egressd` redirects only TCP `{80,443}` (`sdn/main.cpp` `buildNft`: `tcp dport { 80, 443 }
   redirect to :15000`), while `fwdfilter` drops every other overlay-origin forwarded packet.
   A tenant rule like `{"host":"redis.lab.test","ports":[6379]}` resolves (DNS checks
   `hostAllowedForAnyPort`) but no packet reaches egressd and no decision is recorded — the
   client just times out. Either reject/flag non-80/443 egress rules at `/intent` compile time,
   or add an L4 allow/redirect path for them.
2. **`sandboxd` carries but does not enforce domain/SNI allows** (already recorded in
   `docs/sdn-virtax-sandbox.md`); the netns adapter only compiles IP-literal `CIDR → allow`,
   domain rules stay in `domains` with a `policy_note`. Our allowed Redis worked only because
   the intent used an IP literal.
3. **DNS and L7 allowlists disagree for non-HTTP ports** — the DNS allowlist is port-agnostic
   (`hostAllowedForAnyPort`), so a name can resolve even when no allowed port can use it
   (same root as gap 1).

Environment note (not an heimdall bug): on `egress-b` the shared `ip netns` table had ~126
stale entries left by earlier SDN runs ("Peer netns reference is invalid"), and `boxd`
exec sessions see those mounts stale, so the lab was run on `detsim-box` instead.

## Raw evidence

- Full lab run (cases + decisions + nginx access log + posted body): local
  `reports` handoff `sdn-pass-run.log` and the scripts `setup.sh`, `wbapp.nft`, `egressd.json`,
  `nginx.conf`, `run_cases.sh`, `sandbox_redis.py`.
- wb run directories on detsim-box:
  `/data/home/wbapps/wb/.wb/runs/run-20270101-080326-4gFaHU` (HTTP curl),
  `run-20270101-080348-ilhynO` (Redis allowlisted), `run-20270101-080330-IhFGdl` (`nft list`).
