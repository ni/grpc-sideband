# gRPC sideband data support

## Overview
the gRPC sideband library is intended to be used in conjunction with a standard gRPC service to provide low latency or high bandwidth communication between the client and server.  In most cases gRPC streaming support is sufficient but in cases where large amounts of data (>1-2GB/s) needs to be streamed, or the communication needs to happen with very low latency (<30us).

The sideband channel supports a variety of methods for communication:
* SHARED_MEMORY - use a shared memory region for communcation.  This works when both the client and the server are on the same computer.
* DOUBLE_BUFFERED_SHARED_MEMORY - Same as shared memory but with a double buffered memory region so that the server can write the next set of data while the client is reading.
* SOCKETS - uses a standard TCP socket to stream the data.  this is especially useful for testing an implementation since it uses standard hardware.
* SOCKETS_LOW_LATENCY - uses a standard TCP socket that has been configured for low latency use. This will comsume more CPU than a standard socket setup.
* HYPERVISOR_SOCKETS - Not currently implemented.
* RDMA - Uses RDMA to perform the data transfer.  Network cards must both support RDMA.
* RDMA_LOW_LATENCY - Uses RDMA with a low latency communcation model for the data transfer. This will consume more CPU than standard RDMA communication.

This project supports Windows, Linux and Linux RT.

## Message size and failure handling

`SidebandData_BufferSize(token)` returns the largest message payload, in bytes,
that the transport can carry. `ReadSidebandMessage` rejects negative lengths,
lengths above this size, and lengths above `INT_MAX` before reading or parsing a
payload. Zero-length messages are valid. `ReadSidebandMessage` returns `false`
for invalid frames, failed or incomplete reads, and parse failures.
`WriteSidebandMessage` checks the serialized size against the same limit before
serializing, and returns `0` on capacity, serialization, or transport failure.
Otherwise it returns the serialized byte count, which is also `0` for an empty
message.

Shared memory stores an 8-byte length prefix at the start of the mapping, so
`SidebandData_BufferSize` returns the mapping size minus 8. This keeps a length
read from the mapping, which another process can write, inside the mapping.

Socket EOF, including a partial length prefix or payload followed by EOF, ends
the read instead of retrying. Close the sideband stream after a failed read or
write rather than trying to resynchronize its framing.

For RDMA, each message carries an 8-byte length prefix inside the configured
region, so `SidebandData_BufferSize` returns the region size minus 8. Received
frames are rejected when the prefix is negative or describes more data than
was received.

## Sockets listen address

`RunSidebandSocketsAccept` binds its IPv4 listener to the address it is given.
An empty address binds to loopback (`127.0.0.1`), so the sideband port is not
reachable from other machines unless you request it. `[::]`, `::`, and `0.0.0.0`
bind to all interfaces. `[::1]`, `::1`, and `localhost` bind to `127.0.0.1`. An
IPv4 literal or host name binds to that IPv4 address. Other IPv6 addresses are
not supported; the accept function logs an error and returns `-1` instead of
binding more widely than requested.

Earlier versions always bound to all interfaces. To keep that behavior, pass
`[::]` or `0.0.0.0`.

---
## Examples
The [gprc-perf](https://github.com/ni/grpc-perf) performance testing repo contains examples on how you can incorporate sideband communication into your gRPC based API.
### Example 1 - Low Latency Communication
The grpc-perf performance testing repo has a simple example of how to integrate side-band communication with a gRPC API.
The purpose of this example is use the sideband channel for 2-way low latency communication.

Client implementation is in [PerformSidebandMonikerLatencyTest](https://github.com/ni/grpc-perf/blob/606ec6d8fe37ebafe12cd8502885caef179c829b/src/performance_tests.cc#L114)

The server code which implements the initiation of the streaming in [NIPerfTestServer::BeginTestSidebandStream](https://github.com/ni/grpc-perf/blob/606ec6d8fe37ebafe12cd8502885caef179c829b/src/perftest_server.cc#L197)

The client will then use the Data Moniker service to performance the read-write loop which is implemented by the server in [ NIMonikerServer::BeginSidebandStream](https://github.com/ni/grpc-perf/blob/606ec6d8fe37ebafe12cd8502885caef179c829b/src/perftest_server.cc#L299)

The read write loop is implemented by the server in [NIMonikerServer::BeginSidebandStream](https://github.com/ni/grpc-perf/blob/606ec6d8fe37ebafe12cd8502885caef179c829b/src/perftest_server.cc#L299)


### Example 2 - High bandwidth communication
In this example the clinet and server perform a streaming communication call using a standard gRPC bidirectional stream.  A sideband channel is established to transfer large payload data as part of the call.

Client code is in [PerformSidebandReadTest](https://github.com/ni/grpc-perf/blob/606ec6d8fe37ebafe12cd8502885caef179c829b/src/performance_tests.cc#L187)

Server code is in [ NIPerfTestServer::TestSidebandStream](https://github.com/ni/grpc-perf/blob/606ec6d8fe37ebafe12cd8502885caef179c829b/src/perftest_server.cc#L211)

---
## Building
See [Building](docs/building.md)
