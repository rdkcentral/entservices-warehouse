# Proposal

## Why

The Warehouse Thunder plugin (`org.rdk.Warehouse`) has no OpenSpec specification. Its behavior is only described by the generated `Warehouse.md` API reference, which differs from the implementation in several places. A baseline spec of the actual behavior gives future changes a reliable contract.

## What Changes

- Add a baseline spec for the Warehouse plugin describing current, implemented behavior: plugin lifecycle and configuration, the `internalReset`, `isClean`, `lightReset` and `resetDevice` methods, the `resetDone` event, notification registration, non-IARM build behavior and device file dependencies.
- Record where `Warehouse.md` and the implementation disagree; the spec follows the implementation.
- No code or API behavior changes.

## Capabilities

### New Capabilities
- `warehouse`: JSON-RPC/COM-RPC contract of the `org.rdk.Warehouse` plugin, including reset, clean-check and notification behavior.

### Modified Capabilities

## Impact

- Documentation only: new `openspec/specs/warehouse/spec.md` after archive.
- No effect on `plugin/` sources, tests, or build.
