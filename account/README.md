# PaDesk account engine

The same client engine builds as a static library and as a WebAssembly module. The application owns the UI, device proof and networking. The library performs the two local OPAQUE steps using opaque-ke 4.0.1. It must never contact a service on its own.

## Build

Use the Rust toolchain specified by Cargo.toml or later, with Cargo.lock. Run these commands from the PaDesk repository root.

```sh
cargo build --locked --manifest-path account/Cargo.toml --release --lib --target-dir build/account
rustup target add wasm32-unknown-unknown
cd web
npm ci
npm run build:account
npm run build:public
```

The native build produces `padesk_account.lib` on Windows or `libpadesk_account.a` on Linux. Pass its absolute path as `PADESK_ACCOUNT_LIBRARY` and enable `PADESK_REQUIRE_ACCOUNT` in [CMake](../desktop/README.md). The web build copies `padesk_account.wasm` to the ignored path `web/src/account-engine.wasm` before Vite bundles the worker. Rebuild it whenever the account engine or lockfile changes. Distributors can use Rust's `--remap-path-prefix` for their source and registry directories.

## Interface

The C interface in [padesk_account.h](include/padesk_account.h) accepts a bounded UTF-8 JSON input and a separate output buffer. Only the first positive returned length is valid. Treat any non-positive value as failure. Process the operations in a worker. WebAssembly imports `padesk_random` and needs secure platform randomness. See [the browser worker](../web/src/account-worker.ts).

- Begin with the selected mode, the password and, for login, the service's migration parameters. Keep the resulting state in memory. Send only the request object and device proof to the service.
- Finish using the state, original input and server reply. Submit only the proof. The wrapping key is client-only. Never send or log the local inputs, state, passwords, export secrets or raw keys.
- An interactive password change also takes the new password. Rewrap the recovery copy of the same drive key before finishing the change. Never regenerate local identity on an authentication failure.

See [account and history](../docs/storage.md) for lifecycle and recovery. The release includes the crate sources pinned in Cargo.lock and their [notices](../desktop/licenses/account-rust.txt).
