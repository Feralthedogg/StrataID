# Strata ID

[![License](https://img.shields.io/badge/license-BSD--3--Clause-blue.svg)](./LICENSE)
![C](https://img.shields.io/badge/language-C11-informational)
![ID](https://img.shields.io/badge/ID-128--bit-brightgreen)
![Encoding](https://img.shields.io/badge/encoding-Base32hex%2026--chars-orange)

**Strata ID** is a **time-ordered, high-throughput 128-bit ID generator** designed for real-world distributed systems: **multi-threading, multi-process execution, restarts, and clock anomalies**.  
Internally it’s a 128-bit value (`hi`/`lo`), and externally it’s encoded as a **fixed-length 26-character Base32hex** string.

> Goal: not “probably unique”, but **predictably sortable + collision-resistant + fast** under practical failure modes.

> [!IMPORTANT]
> Strata ID is designed for **real-world failure modes**: multi-threading, multi-process contention,
> restarts, and clock anomalies. Correctness relies on **identity discipline** (`node_id`, `gen_id`)
> and (by default) **local persistence + OS file locking**.

---

## Why

Many common ID approaches fall short when you care about:

- **lexicographical order = chronological order**
- **restart safety** (no accidental overlaps after reboot/redeploy)
- **multi-process contention** (two processes generating with the same identity)
- **high QPS without lock bottlenecks**

Strata ID focuses on:

- **time ordering**
- **restart collision prevention**
- **process-level exclusivity**
- **lock-free multi-thread scaling (TLS + CAS)**

---

## Key Properties

- **Time-ordered**: timestamp (ms) in the upper 64 bits.
- **Lexicographical sorting**: fixed-length (26) + **big-endian** encoding makes string order track time order.
- **Practical uniqueness boundary**:
  - `node_id` (machine / deployment identity)
  - `boot_era` (persistent restart-era counter)
  - `gen_id` (generator identity within the node)
  - `seq` (monotonic sequence within the same millisecond)

> [!NOTE]
> The encoder in this repo emits **lowercase** Base32hex (`0-9a-v`).  
> The decoder accepts **both lowercase and uppercase**. If you need uppercase output, convert after encoding.

---

## ID Format

### Bit Layout (128-bit)

- **High 64 bits**: `time_ms` (Unix milliseconds)
- **Low 64 bits**: `node(24) | boot(16) | gen(8) | seq(16)`

![ID Bit Layout](./image/shots/1-layout.png)

### Encoding (Base32hex, 26 chars)

- **Fixed length**: 26 characters
- **Alphabet**: Base32hex (`0-9a-v`, case-insensitive decode)
- **Serialization**: big-endian (for lexicographical time ordering)

> 128 bits encoded in Base32 maps to a 26-char envelope (130 bits). Fixed length is intentional.

---

## Initialization & Collision Prevention

Strata ID prevents common collision modes via two steps:

1) **Persistent `boot_era`**
- Reads `boot_era.txt`, increments, and writes back.
- Each restart bumps the era to reduce overlap risk with previously issued IDs.

2) **OS-level process exclusivity (file lock)**
- Prevents two processes from running with the same `(node_id, gen_id)` identity.
- If lock acquisition fails, initialization fails.

![Initialization & Collision Prevention](./image/shots/2-init.png)

> [!IMPORTANT]
> `boot_era` is bumped during init. Even if init later fails, bumping early reduces ambiguous overlap scenarios after partial startups/crashes.

> [!IMPORTANT]
> By default, Strata ID prevents restart/process overlap using:
>
> 1) **Persistent `boot_era`** (incremented on init)
> 2) **OS-level lock file** (exclusive per `(node_id, gen_id)`)
>
> If lock acquisition fails, initialization fails with `STRATA_ERR_LOCK_CONFLICT`.
> Use `strata_last_os_error()` to retrieve platform-specific error details.

---

## Generator Modes

### 1) Single Generator (Local State)

A simple state machine for single-thread/single-generator use:

- If `now_ms < last_ms`, clamp to preserve monotonicity.
- If `now_ms == last_ms`, increment `seq`.
- If `seq` wraps (16-bit), bump `last_ms` by 1 and reset `seq`.

![Single Generator](./image/shots/3-single.png)

---

### 2) Shared Generator (TLS + CAS)

High-performance multi-thread design:

- Global atomics:
  - `base_unix_ms` (atomic u64)
  - `packed(delta:48 | seq:16)` (atomic u64)

- Per-thread TLS cache:
  - reserves a **sequence range block** (e.g., 100..200)
  - TLS hit: emit IDs with zero contention
  - TLS miss: reserve a new block via CAS on the global packed state

![Shared Generator](./image/shots/4-shared.png)

> [!IMPORTANT]
> **`strata_tls_t` is per-thread state.**
>
> Each thread must use a **distinct** `strata_tls_t` instance.
> Do **not** share one TLS object across multiple threads.

#### FAST Mode (optional)

- Uses **QPC / CLOCK_MONOTONIC** for cheaper high-frequency time checks.
- Periodic **resync** every N calls (e.g., 1024) to mitigate drift.
- Falls back to NORMAL mode if FAST init fails.

> [!NOTE]
> FAST mode uses a **cheap monotonic counter** (Windows QPC / POSIX `CLOCK_MONOTONIC`) anchored to
> a wall-clock snapshot, and periodically **re-syncs** to mitigate drift.
>
> If FAST initialization fails, the generator may fall back to NORMAL mode.

---

## Reserve Block & Rebase Logic

The shared generator relies on a “reserve block” primitive:

- `reserve_block(want_delta, block)`:
  - loads global packed state
  - calculates `(begin..end)` sequence range
  - handles boundary/overflow around `0xFFFF`
  - CAS loop with `cpu_relax()` on contention

Rebase is an optimization/safety mechanism:
- when `delta` grows too large, reset delta to 0
- atomically add the old delta into `base_unix_ms`

![Reserve Block & Rebase Logic](./image/shots/5-reserve.png)

> [!TIP]
> `block_size` trades contention for per-thread cache locality.
>
> Typical starting points:
> - low/moderate contention: `256` or `1024`
> - very high contention: `2048..8192`
>
> Always benchmark your workload.

> [!CAUTION]
> `block_size` must be in **1..65535**. Values outside this range return `STRATA_ERR_BLOCK_TOO_LARGE`.

---

## API Reference

All public APIs are declared in: `include/strata_id/strata_id.h`

### Types

| Type | Description |
|---|---|
| `strata_id_t` | 128-bit ID as `{ uint64_t hi, lo; }` |
| `strata_u128_t` | Back-compat alias of `strata_id_t` |
| `strata_mode_t` | `STRATA_MODE_NORMAL` / `STRATA_MODE_FAST` |
| `strata_rc_t` | Return codes (0 = OK, negative = error) |
| `strata_gen_t` | Opaque single-generator handle |
| `strata_shared_t` | Opaque shared-generator handle |
| `strata_tls_t` | Per-thread cache for shared mode (**must be unique per thread**) |

### Return codes (common)

| Code | Meaning |
|---|---|
| `STRATA_OK` | Success |
| `STRATA_ERR_ARG` | Invalid argument |
| `STRATA_ERR_IO` | I/O failure |
| `STRATA_ERR_OOM` | Out of memory |
| `STRATA_ERR_CLOCK` | Clock issue |
| `STRATA_ERR_PERSIST` | Persistence init failure |
| `STRATA_ERR_LOCK_CONFLICT` | Lock already held (identity already in use) |
| `STRATA_ERR_DELTA_RANGE` | Internal delta exceeded allowed range |
| `STRATA_ERR_BASE32` | Invalid Base32hex input |
| `STRATA_ERR_BLOCK_TOO_LARGE` | `block_size` invalid (0 or > 65535) |

> [!TIP]
> On persistence/locking failures, call `strata_last_os_error()` for platform-specific error (Windows `GetLastError()` / POSIX `errno` mirror).

### Single-generator API

| Function / Macro | Signature | Notes |
|---|---|---|
| `strata_init` | `int strata_init(strata_gen_t *g, uint32_t node_id, strata_mode_t mode, const char *boot_path, uint32_t gen_id);` | Initialize generator |
| `strata_next` | `int strata_next(strata_gen_t *g, strata_id_t *out);` | Generate next ID |
| `strata_destroy` | `void strata_destroy(strata_gen_t *g);` | Release resources |
| `STRATA_INIT` | macro wrapper | Adds compile-time checks (when args are constants) |

### Shared-generator API

| Function / Macro | Signature | Notes |
|---|---|---|
| `strata_shared_init` | `int strata_shared_init(strata_shared_t *s, uint32_t node_id, strata_mode_t mode, const char *boot_path, uint32_t gen_id);` | Initialize shared generator |
| `strata_shared_next` | `int strata_shared_next(strata_shared_t *s, strata_tls_t *tls, strata_id_t *out);` | Generate one ID (block=1) |
| `strata_shared_next_checked` | `int strata_shared_next_checked(strata_shared_t *s, strata_tls_t *tls, uint32_t block_size, strata_id_t *out);` | Generate ID with block reservation |
| `strata_shared_destroy` | `void strata_shared_destroy(strata_shared_t *s);` | Release resources |
| `STRATA_SHARED_INIT` | macro wrapper | Adds compile-time checks (when args are constants) |
| `STRATA_SHARED_NEXT_CHECKED` | macro wrapper | Adds compile-time block checks (constants) |

### Encoding / decoding

| Function | Signature | Notes |
|---|---|---|
| `strata_id_to_base32` | `char *strata_id_to_base32(const strata_id_t *id, char out[27]);` | Returns `out` or NULL |
| `strata_id_from_base32` | `int strata_id_from_base32(const char *s, strata_id_t *out);` | Requires length 26 |
| `strata_u128_to_hex` | `void strata_u128_to_hex(strata_u128_t v, char out33[33]);` | Debug (32 hex chars + NUL) |

### Allocation helpers (optional)

| Function | Signature | Notes |
|---|---|---|
| `strata_shared_new` | `strata_shared_t *strata_shared_new(void);` | Convenience allocator (`calloc`) |
| `strata_shared_free` | `void strata_shared_free(strata_shared_t *p);` | Free helper |
| `strata_gen_new` | `strata_gen_t *strata_gen_new(void);` | Convenience allocator (`calloc`) |
| `strata_gen_free` | `void strata_gen_free(strata_gen_t *p);` | Free helper |

---

## Build

- Windows builds use GCC or Clang (MinGW/clang). MSVC is not supported.
- `make` builds the shared library and static archive into `build/`.
- `make test` builds all test binaries into `build/tests/`.
- `make shared` builds only the shared library.

## Quick Start (C)

### Shared generator (recommended for high QPS)

```c
#include <stdio.h>
#include "strata_id/strata_id.h"

int main(void) {
  strata_shared_t *s = strata_shared_new();
  strata_tls_t tls = (strata_tls_t){0};

  int rc = STRATA_SHARED_INIT(s, 0x123456u, STRATA_MODE_FAST, NULL, 0x01u);
  if (rc != STRATA_OK) {
    printf("init failed rc=%d os_err=%u\n", rc, strata_last_os_error());
    return 1;
  }

  strata_id_t id;
  rc = STRATA_SHARED_NEXT_CHECKED(s, &tls, 1024u, &id);
  if (rc != STRATA_OK) return 2;

  char s26[STRATA_ID_BASE32_BUFSZ];
  strata_id_to_base32(&id, s26);
  printf("%s\n", s26);

  strata_shared_destroy(s);
  strata_shared_free(s);
  return 0;
}
````

> [!IMPORTANT]
> `strata_tls_t` must be **one instance per thread**. Sharing a TLS object across threads violates the design assumptions and can break uniqueness.

### Single generator (simple)

```c
strata_gen_t *g = strata_gen_new();
if (STRATA_INIT(g, node_id, STRATA_MODE_NORMAL, NULL, gen_id) != STRATA_OK) { /* ... */ }

strata_id_t id;
strata_next(g, &id);

strata_destroy(g);
strata_gen_free(g);
```

---

## Best Practices & Pitfalls

> [!WARNING]
> **A duplicated `node_id` is not a “maybe” problem. It will eventually become a real incident.**
> Ensure `node_id` is unique across the entire deployment (env/allocator/service discovery/orchestrator assignment).

> [!CAUTION]
> **Identity collisions are not theoretical.**
> If two live processes generate with the same `(node_id, gen_id)`, duplicates become possible.
>
> Minimum requirements:
>
> * `node_id` must be **unique cluster-wide**.
> * `gen_id` must be **unique per process** within the same `node_id`.
> * If you run multiple processes on one machine, assign distinct `(node_id, gen_id)` pairs.

### Identity rules

* Multiple processes on the same host must use distinct `(node_id, gen_id)` pairs.
* If two processes start with the same identity, init should fail due to lock conflict (expected behavior).

### Persistence / boot_path

* `boot_path` points to the `boot_era.txt` file.
* `NULL` selects a platform default path.

> [!NOTE]
> Strata can emit compile-time warnings for **literal** `boot_path` strings (portability checks),
> such as:
>
> * path is “too long” for Windows/POSIX portability guidance
> * Windows build sees a POSIX-absolute literal (starts with `/`)
>
> In strict builds these warnings are on by default. Disable globally with
> `-DSTRATA_BOOT_PATH_WARNINGS=0` or selectively with `STRATA_UNSAFE_CT_DISABLE_*`.

### block_size tuning (shared)

* `block_size` is the size of the per-thread reserved sequence range.
* Common sweet spots are `256..4096` depending on contention and cache behavior.

> [!TIP]
> Benchmark `1, 16, 256, 1024, 8192, 65535` and pick the best curve for your workload.

### FAST mode notes

* FAST uses a cheap monotonic counter (QPC or `CLOCK_MONOTONIC`) anchored to a wall-clock snapshot.
* It periodically re-syncs to reduce long-term drift.
* If init fails or platform constraints exist, the generator can fall back to NORMAL mode.

---

## Build-time Configuration (knobs)

Key macros live in `strata_config.h`:

* `STRATA_STRICT` : master strictness switch (controls defaults for STRATA_REQUIRE_* and STRATA_BOOT_PATH_WARNINGS)
* `STRATA_ENABLE_UNSAFE` : compile unsafe APIs (advanced integration)
* `STRATA_REQUIRE_LOCKFREE64` : require always lock-free 64-bit atomics (compile-time check)
* `STRATA_REQUIRE_CACHELINE_SANITY` : validate `STRATA_CACHELINE_BYTES` (32..256, power-of-two)
* `STRATA_CACHELINE_BYTES` : assumed cacheline size for sanity checks (default 64)
* `STRATA_REQUIRE_FAST_RESYNC_RANGE` : require `STRATA_FAST_RESYNC_POW2 < 32`
* `STRATA_BOOT_PATH_WARNINGS` : compile-time warnings for literal boot paths (defaults to STRATA_STRICT)
* `STRATA_UNSAFE_CT_DISABLE_*` : per-warning/per-error toggles for compile-time diagnostics
* `STRATA_EMIT_UNSAFE_NOTES` : emit a build note when unsafe APIs are enabled

Compile-time warnings are intended to keep portability issues visible in strict builds.
If they are too noisy, disable them globally with `STRATA_BOOT_PATH_WARNINGS=0` or
use the `STRATA_UNSAFE_CT_DISABLE_*` toggles. In non-strict builds (`STRATA_STRICT=0`),
warnings are off by default.

Override with `-D...`:

```sh
cc ... -DSTRATA_STRICT=0 -DSTRATA_ENABLE_UNSAFE=1
```

---

## UNSAFE Mode (Advanced)

UNSAFE mode exists to integrate Strata ID into environments where:

* persistence is stored in a **distributed** system (e.g., etcd/Consul/DB),
* process exclusivity is managed by a **distributed lock**,
* time comes from a **custom clock source**,
* or you must run without touching local disk.

Enable at build time:

```sh
cc ... -DSTRATA_ENABLE_UNSAFE=1
```

> [!DANGER]
> **UNSAFE mode transfers critical invariants to the caller.**
>
> If you enable UNSAFE APIs (`-DSTRATA_ENABLE_UNSAFE=1`) and mis-handle:
>
> * identity exclusivity (`node_id`, `gen_id`)
> * boot-era persistence
> * distributed locking
> * time monotonicity
>
> you can create **real duplicates** across processes or after restarts.

### What UNSAFE is allowed to change

Depending on the selected flags, UNSAFE may:

* Replace local `boot_era` persistence with caller-provided storage.
* Replace local OS file lock with caller-provided distributed locking.
* Provide a custom `time_now_ms` source and optional monotonic enforcement.
* Provide a custom `cpu_relax` for spin loops.

### High-level invariants you MUST preserve

1. **Identity uniqueness**

* No two concurrently active generators may share the same `(node_id, gen_id)`.

2. **Restart-era correctness**

* `boot_era` must change on restart boundaries (or you must guarantee the old era is never reused while old IDs might still be generated/used).

3. **Time monotonicity expectations**

* If you feed a custom clock, it must not move backwards, *or* you must enable/implement monotonic enforcement.

4. **Reentrancy safety**

* Do not call generator APIs from inside callbacks unless you fully understand the consequences and provide external exclusion.

> [!WARNING]
> **Reentrancy:** the `on_rebase` / observer-style callback must not call back into the same generator instance
> unless you implement your own external exclusion and understand the shared-mode CAS interactions.

### Recommended UNSAFE usage patterns

#### A) Distributed boot_era + distributed lock (strongest)

Use this when multiple machines/processes may take over the same `(node_id, gen_id)` identity over time.

* Store `boot_era` in a durable shared store (atomic increment).
* Use a distributed lock keyed by `(node_id, gen_id)` for exclusivity.

**Guarantee:** at most one live generator per identity, and restarts bump era globally.

#### B) No persistence (ephemeral generators) — only if identity is rotated

If you disable persistence entirely, you must rotate identity such that reuse is impossible:

* rotate `gen_id` per deploy,
* or rotate `node_id` per deployment epoch,
* or guarantee old generators are terminated before new ones start.

> [!DANGER]
> “No persistence + reused identity” is a classic path to duplicates after crash/redeploy.
> Only use this if your orchestration guarantees a fresh identity namespace.

#### C) Custom time source

If `time_now_ms` can jump backwards, you must either:

* enforce monotonicity in the hook, or
* enable the library’s monotonic enforcement flag (if present).

---

## Capacity & Limits

* **Per instance throughput**: `seq(16-bit)` → up to **65,536 IDs / ms / instance**
* **Node space**: `node(24-bit)` → up to **16,777,216 nodes**
* **Boot era**: `boot(16-bit)` → wraps after **65,536** increments

> [!CAUTION]
> `boot_era` wrap is operational. If you expect extremely frequent restarts over years,
> define a policy (monitoring, rotation, or storage namespace migration) well before wrap.

---

## License

BSD 3-Clause License. See [LICENSE](./LICENSE).
