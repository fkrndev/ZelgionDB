# ZelgionDB

> In-memory key-value store with job queue, pub/sub, AOF persistence, and built-in dashboard.
> Written in C. Redis-compatible wire protocol (RESP).

[![Language](https://img.shields.io/badge/language-C-777BB4.svg)](https://en.wikipedia.org/wiki/C_(programming_language))
[![Protocol](https://img.shields.io/badge/protocol-RESP-DC382D.svg)](https://redis.io/docs/reference/protocol-spec/)
[![License](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20%7C%20macOS-0078D4.svg)](#)
[![Tests](https://img.shields.io/badge/tests-20%2F20%20pass-brightgreen.svg)](#tests)

**[Quick Start](#quick-start)** ·
**[Features](#features)** ·
**[Architecture](#architecture)** ·
**[Dashboard](#dashboard)** ·
**[Persistence](#persistence)** ·
**[Benchmark](#benchmark)**

---

## Quick Start

### Build

```bash
make
```

### Run

```bash
# Without persistence
./zelgiondb --dashboard dashboard

# With AOF persistence
./zelgiondb --aof dump.aof --aof-fsync always --dashboard dashboard
```

### Use with redis-cli

```bash
redis-cli -p 6380
> SET hello world
OK
> GET hello
"world"
> INCR counter
(integer) 1
> HSET user:1 name Alice
(integer) 1
> HGET user:1 name
"Alice"
> LPUSH mylist a b c
(integer) 3
> RPOP mylist
"a"
> ENQUEUE email "send to bob"
"job-1786278941930-1"
> DEQUEUE email
"job-1786278941930-1|send to bob"
> SUBSCRIBE news
Reading messages... (press Ctrl-C to quit)
> PUBLISH news "hello"
(integer) 1
> DBSIZE
(integer) 2
```

### Open Dashboard

```
http://localhost:8081
```

---

## Features

### Key-Value Store (Redis-compatible)

| Command | Description |
|---------|-------------|
| `SET key value [EX s] [PX ms]` | Set string value |
| `GET key` | Get string value |
| `DEL key [key...]` | Delete keys |
| `EXISTS key [key...]` | Check if keys exist |
| `EXPIRE key seconds` | Set TTL |
| `INCR key` | Increment by 1 |
| `DECR key` | Decrement by 1 |
| `INCRBY key n` | Increment by n |
| `DECRBY key n` | Decrement by n |
| `HSET key field value` | Set hash field |
| `HGET key field` | Get hash field |
| `HDEL key field` | Delete hash field |
| `LPUSH key value` | Push to list head |
| `RPOP key` | Pop from list tail |
| `DBSIZE` | Number of keys |
| `FLUSHDB` | Clear all keys |
| `INFO` | Server info |
| `PING` | Health check |
| `ECHO msg` | Echo message |

### Job Queue (Horizon-style)

| Command | Description |
|---------|-------------|
| `ENQUEUE queue_name payload` | Add job to queue |
| `DEQUEUE queue_name` | Get next job (returns `job_id\|payload`) |
| `ACK queue_name job_id` | Mark job done |
| `FAIL queue_name job_id` | Mark job failed (auto-retry up to 3x) |

### Pub/Sub

| Command | Description |
|---------|-------------|
| `SUBSCRIBE channel` | Subscribe to channel |
| `PUBLISH channel message` | Publish to channel |

### Persistence (AOF)

| Option | Description |
|--------|-------------|
| `--aof <file>` | Enable AOF persistence |
| `--aof-fsync always` | fsync after every write (safe, slow) |
| `--aof-fsync everysec` | fsync once per second (default, balanced) |
| `--aof-fsync no` | Let OS handle fsync (fast, may lose data on crash) |

---

## Dashboard

Built-in web dashboard at `http://localhost:8081`.

### Views

| View | Features |
|------|----------|
| **Overview** | Key count, total commands, connections, live commands/sec chart |
| **Keys** | Browse all keys, search, click key for detail (type + value), delete key |
| **Queues** | List active queues with status badges (pending/processing/failed) |
| **Pub/Sub** | List active channels with subscriber count |

### REST API

| Method | Endpoint | Description |
|--------|----------|-------------|
| `GET` | `/api/stats` | Server stats (keys, commands, connections) |
| `GET` | `/api/keys` | List all keys |
| `GET` | `/api/key/:key` | Get key detail (type + value) |
| `DELETE` | `/api/key/:key` | Delete a key |
| `GET` | `/api/queues` | List active queues |
| `GET` | `/api/pubsub/channels` | List pub/sub channels with subscriber count |

---

## Architecture

```
+-------------------------------------------+
|         ZelgionDB Server (C)              |
|                                           |
|  +-------------+    +-------------+      |
|  | RESP Server |    | HTTP Server |      |
|  | (port 6380) |    | (port 8081) |      |
|  +------+------+    +------+------+
|         |                  |
|  +------v------------------v------+      |
|  |        Core Database          |      |
|  |  +-------+ +------+ +------+ |      |
|  |  |String | | Hash | | List | |      |
|  |  +-------+ +------+ +------+ |      |
|  |  +----------+ +---------+    |      |
|  |  |Job Queue | | Pub/Sub |    |      |
|  |  +----------+ +---------+    |      |
|  |  +-----------------------+   |      |
|  |  |    AOF Persistence    |   |      |
|  |  +-----------------------+   |      |
|  +------------------------------+      |
+-------------------------------------------+
```

### Components

| Component | File | Description |
|-----------|------|-------------|
| SDS | `src/sds.c` | Simple Dynamic Strings (Redis-style) |
| Dict | `src/dict.c` | Hash table (open addressing, linear probing) |
| RESP | `src/resp.c` | RESP protocol parser & builder |
| DB | `src/db.c` | Core database (string/hash/list + expiry) |
| Commands | `src/commands.c` | Command dispatcher (20+ commands) |
| Server | `src/net/server.c` | TCP server (select-based, cross-platform) |
| Queue | `src/queue/queue.c` | Job queue with retry |
| PubSub | `src/pubsub/pubsub.c` | Channel-based pub/sub |
| HTTP | `src/http/http.c` | Embedded HTTP server + REST API |
| AOF | `src/persist/aof.c` | Append-only file persistence |

---

## Persistence

ZelgionDB supports AOF (Append-Only File) persistence. Every write command is
appended to a file. On restart, the file is replayed to restore the database state.

### How it works

1. **Write path**: Every write command (SET, DEL, INCR, HSET, HDEL, LPUSH, RPOP,
   ENQUEUE, DEQUEUE, ACK, FAIL) is serialized to RESP format and appended to the AOF file.
2. **Read path**: Read-only commands (GET, HGET, EXISTS, etc.) are not logged.
3. **Replay**: On startup, the AOF file is parsed and each command is re-executed
   against a fresh database.
4. **fsync policy**: Controls how often data is flushed to disk.

### Usage

```bash
# Start with AOF (everysec fsync — default)
./zelgiondb --aof dump.aof --dashboard dashboard

# Start with AOF (fsync after every write — safest)
./zelgiondb --aof dump.aof --aof-fsync always --dashboard dashboard

# Start without persistence
./zelgiondb --dashboard dashboard
```

### Verification

```bash
# Write data
redis-cli -p 6380 SET persist_test "hello"
redis-cli -p 6380 INCR counter
redis-cli -p 6380 INCR counter

# Stop server (Ctrl+C)

# Restart — data is restored
./zelgiondb --aof dump.aof --dashboard dashboard

# Verify
redis-cli -p 6380 GET persist_test    # → "hello"
redis-cli -p 6380 GET counter         # → "2"
```

---

## Benchmark

```bash
# Start ZelgionDB
./zelgiondb &

# Benchmark with redis-benchmark
redis-benchmark -p 6380 -t set,get -n 100000 -c 50
```

Expected performance (single thread, local machine):

```
SET:  ~400,000 ops/sec
GET:  ~500,000 ops/sec
PING: ~600,000 ops/sec
```

---

## Development

### Build

```bash
make          # optimized build
make debug    # debug build with -g -O0
```

### Test

```bash
make test
```

Test results:

```
SDS:   8/8 PASS  (sds_from, sds_cat, sds_dup, sds_len, sds_catprintf, sds_from_longlong, sds_cmp, sds_range)
Dict:  4/4 PASS  (dict_set_get, dict_del, dict_many, dict_has)
RESP:  8/8 PASS  (simple_string, error, integer, bulk, nil_bulk, array, incomplete, command)
Total: 20/20 PASS
```

### CLI Options

```
Usage: zelgiondb [options]

Options:
  --host <addr>       Bind address (default: 0.0.0.0)
  --resp-port <port>  RESP TCP port (default: 6380)
  --http-port <port>  HTTP dashboard port (default: 8081)
  --dashboard <dir>   Dashboard files directory (default: ./dashboard)
  --aof <file>        Enable AOF persistence to <file> (default: off)
  --aof-fsync <mode>  always | everysec | no (default: everysec)
  --help              Show this help
```

### Project Structure

```
zelgiondb/
├── src/
│   ├── sds.c / sds.h              # Simple Dynamic Strings
│   ├── dict.c / dict.h            # Hash table
│   ├── resp.c / resp.h            # RESP protocol
│   ├── db.c / db.h                # Core database
│   ├── commands.c / commands.h    # Command dispatcher
│   ├── main.c                     # Entry point
│   ├── net/
│   │   └── server.c / server.h    # TCP server
│   ├── queue/
│   │   └── queue.c / queue.h      # Job queue
│   ├── pubsub/
│   │   └── pubsub.c / pubsub.h    # Pub/Sub
│   ├── http/
│   │   └── http.c / http.h        # HTTP server + REST API
│   └── persist/
│       └── aof.c / aof.h          # AOF persistence
├── dashboard/
│   ├── index.html                 # Dashboard UI
│   ├── style.css                  # Dark theme
│   └── app.js                     # Frontend logic
├── tests/
│   ├── test_sds.c                 # 8 tests
│   ├── test_dict.c                # 4 tests
│   └── test_resp.c                # 8 tests
├── Makefile
└── README.md
```

---

## License

MIT
