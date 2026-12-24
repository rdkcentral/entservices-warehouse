# warehouse Specification

## Overview

Defines the externally observable contract of the `org.rdk.Warehouse` Thunder plugin: device reset operations, the customer-data clean check, and reset-completion notifications.

## Description

The `org.rdk.Warehouse` plugin exposes `internalReset`, `isClean`, `lightReset` and `resetDevice` methods and a `resetDone` event. The implementation runs out of process and is loaded from `libWPEFrameworkWarehouseImplementation.so`. Operational failures are reported through `success` and `error` fields rather than transport-level errors. See the Requirements section for the detailed contract.

## Requirements

### Requirement: Plugin identity and activation
The plugin SHALL be exposed with callsign `org.rdk.Warehouse`, interface version 1.0.0, SHALL NOT start automatically, and SHALL require the `Platform` precondition. Its implementation SHALL run out of process and be loaded from `libWPEFrameworkWarehouseImplementation.so`.

#### Scenario: Default configuration
- **WHEN** the plugin configuration is generated with defaults
- **THEN** callsign is `org.rdk.Warehouse`, autostart is false, and precondition is `Platform`

#### Scenario: Implementation unavailable
- **WHEN** the implementation cannot be created within 5000 ms during activation
- **THEN** activation fails with the message `Warehouse plugin could not be initialised`

#### Scenario: Implementation process dies
- **WHEN** the out-of-process implementation connection is deactivated while the plugin is active
- **THEN** the plugin is deactivated with a failure reason

### Requirement: Result reporting
Each reset method (`internalReset`, `lightReset`, `resetDevice`) SHALL report a boolean `success` and a string `error`. Operational failures SHALL be reported through `success=false` and `error`, not through a transport-level error.

#### Scenario: Operational failure
- **WHEN** a reset method fails for a documented reason such as a wrong pass phrase
- **THEN** the call completes normally with `success=false` and a non-empty `error`

### Requirement: Internal reset authorization
`internalReset` SHALL only proceed when `passPhrase` is exactly `FOR TEST PURPOSES ONLY`.

#### Scenario: Incorrect pass phrase
- **WHEN** `internalReset` is called with an empty or different `passPhrase`
- **THEN** it returns `success=false` and `error="incorrect pass phrase"` and performs no reset

### Requirement: Internal reset blocked on production images
`internalReset` SHALL refuse to run on a production image, identified by an `imagename:` line containing `PROD` in `/version.txt`.

#### Scenario: Production image
- **WHEN** the pass phrase is correct and `/version.txt` has an `imagename:` line containing `PROD`
- **THEN** it returns `success=false` and `error="version is PROD"` and performs no reset

### Requirement: Internal reset execution
On a non-production image with a correct pass phrase, `internalReset` SHALL delete `/opt/drm`, `/opt/www/whitebox` and `/opt/www/authService` and then reboot the device through `/rebootNow.sh`.

#### Scenario: Successful internal reset
- **WHEN** the pass phrase is correct, the image is not PROD, and the delete-and-reboot command exits with status 0
- **THEN** it returns `success=true`

#### Scenario: Missing version file
- **WHEN** `/version.txt` is absent or unreadable and the pass phrase is correct
- **THEN** the image is treated as non-production and the reset proceeds

### Requirement: Clean check data source
`isClean` SHALL evaluate the path list in `/lib/rdk/wh_api_5.conf`, ignoring empty lines and lines starting with `#`, `[` or `. `.

#### Scenario: Config file missing
- **WHEN** `/lib/rdk/wh_api_5.conf` cannot be opened
- **THEN** it returns `success=false`, `clean=false`, `error="Can't open file /lib/rdk/wh_api_5.conf"`, and `files` containing one empty string

#### Scenario: Config file has no paths
- **WHEN** the file contains no usable path lines
- **THEN** it returns `success=false`, `clean=false`, `error="file /lib/rdk/wh_api_5.conf doesn't have any lines with paths"`, and `files` containing one empty string

### Requirement: Clean check path resolution
Paths in the clean check SHALL support wildcards and `$VARIABLE` references resolved from `/etc/device.properties`. A path whose variable resolves to an empty value SHALL be skipped. A path with `|` SHALL treat the first segment as the search path and the remaining segments as exclusions.

#### Scenario: Unresolved variable
- **WHEN** a path references a variable absent or empty in `/etc/device.properties`
- **THEN** that path is skipped and does not affect the result

#### Scenario: Wildcard path
- **WHEN** a path contains `*`, `?` or `+`
- **THEN** every matching entry, excluding exclusion patterns, is evaluated

### Requirement: Clean check age filter
`isClean` SHALL treat `age` as seconds. When `age` is greater than -1, only entries last modified more than `age` seconds ago SHALL be reported. When `age` is -1, every existing entry SHALL be reported.

#### Scenario: Old file reported
- **WHEN** a configured file exists and was modified more than `age` seconds ago
- **THEN** its path is included in `files`

#### Scenario: Recent file ignored
- **WHEN** a configured file was modified `age` seconds ago or less
- **THEN** its path is not included in `files`

#### Scenario: Age of -1
- **WHEN** `age` is -1 and a configured file exists
- **THEN** its path is included in `files` regardless of modification time

### Requirement: Clean check result
`isClean` SHALL return `success=true` with `clean=true` when no entries are reported, and `clean=false` with the entry paths in `files` otherwise. When `clean` is true, `files` SHALL contain a single empty string.

#### Scenario: Device clean
- **WHEN** the check completes and no entries match
- **THEN** it returns `success=true`, `clean=true`, `files=[""]`, and empty `error`

#### Scenario: Device not clean
- **WHEN** the check completes and at least one entry matches
- **THEN** it returns `success=true`, `clean=false`, and `files` listing each matching path

### Requirement: Light reset
`lightReset` SHALL delete application data (streaming-app storage, XDG data and cache directories, QT application data, `hn_service_settings.conf`, `proxies.conf`, and `rdkservicestore`) without a reboot. `SD_CARD_MOUNT_PATH` SHALL be taken from the environment, falling back to the `mmcblk0p1` mount in `/proc/mounts`.

#### Scenario: Successful light reset
- **WHEN** `lightReset` is called and the delete command exits with status 0
- **THEN** it returns `success=true`

#### Scenario: Delete command fails
- **WHEN** the delete command exits with a non-zero status
- **THEN** it returns `success=false`

### Requirement: Reset device types
`resetDevice` SHALL select the reset by case-sensitive `resetType`: `COLD`, `FACTORY`, `USERFACTORY`, `WAREHOUSE_CLEAR`. Any other value, including an empty string or lowercase variants, SHALL perform a warehouse reset.

#### Scenario: Known type
- **WHEN** `resetType` is `FACTORY`
- **THEN** the factory reset is run through `/lib/rdk/deviceReset.sh`

#### Scenario: Unknown type
- **WHEN** `resetType` is `factory` or any unlisted value
- **THEN** a warehouse reset is run

### Requirement: Reset device is asynchronous
`resetDevice` SHALL run the reset on a background worker and return `success=true` once the request is accepted, without waiting for the reset to complete. A new request SHALL wait for any previous reset worker to finish before starting.

#### Scenario: Request accepted
- **WHEN** `resetDevice` is called on a build with IARM Bus support
- **THEN** it returns `success=true` before the reset completes

### Requirement: Reboot suppression
`suppressReboot` SHALL apply only to the warehouse reset and `WAREHOUSE_CLEAR`. `COLD`, `FACTORY` and `USERFACTORY` SHALL ignore it and complete with a reboot flow.

#### Scenario: Warehouse reset without reboot
- **WHEN** `resetType` is `WAREHOUSE` (or unlisted) and `suppressReboot` is true
- **THEN** the device is reset without a reboot

#### Scenario: Cold reset ignores suppression
- **WHEN** `resetType` is `COLD` and `suppressReboot` is true
- **THEN** the cold factory reset still reboots the device

### Requirement: Reset completion notification
The plugin SHALL emit `resetDone` with `success` and `error` after a warehouse reset or `WAREHOUSE_CLEAR` that was run with `suppressReboot=true`. It SHALL emit `success=true` with an empty `error` on success and `success=false` with `error="Reset failed"` on failure. Other combinations SHALL NOT emit `resetDone` on completion.

#### Scenario: Suppressed-reboot reset succeeds
- **WHEN** a warehouse reset runs with `suppressReboot=true` and succeeds
- **THEN** every registered observer receives `resetDone` with `success=true` and `error=""`

#### Scenario: Suppressed-reboot reset fails
- **WHEN** a warehouse reset runs with `suppressReboot=true` and the script fails
- **THEN** observers receive `resetDone` with `success=false` and `error="Reset failed"`

#### Scenario: Factory reset
- **WHEN** `resetType` is `FACTORY`
- **THEN** no `resetDone` event is emitted on completion

### Requirement: Reset request submission failure
If the reset worker cannot be started, or the build lacks IARM Bus support, the plugin SHALL emit `resetDone` with `success=false` and `error="exception in submitting request"`.

#### Scenario: Worker cannot start
- **WHEN** starting the reset worker raises an exception
- **THEN** observers receive `resetDone` with `success=false` and `error="exception in submitting request"`

### Requirement: Notification registration
The implementation SHALL accept registration of notification observers, ignore a duplicate registration of the same observer, and deliver each `resetDone` event to every registered observer. Unregistering an unknown observer SHALL return a general error.

#### Scenario: Duplicate registration
- **WHEN** the same observer is registered twice
- **THEN** it is stored once and receives each event once

#### Scenario: Unregister unknown observer
- **WHEN** an observer that was never registered is unregistered
- **THEN** the call returns `ERROR_GENERAL`

### Requirement: Behavior without IARM Bus support
On builds without IARM Bus support, `internalReset` and `lightReset` SHALL fail with `error="No IARMBUS"` and `resetDevice` SHALL emit the submission-failure `resetDone` event.

#### Scenario: Light reset without IARM Bus
- **WHEN** `lightReset` is called on a build without IARM Bus support
- **THEN** it returns `success=false` and `error="No IARMBUS"`

### Requirement: Device file dependencies
The plugin SHALL depend on these device paths: `/lib/rdk/deviceReset.sh` and `/rebootNow.sh` (reset and reboot), `/lib/rdk/wh_api_5.conf` (clean-check paths), `/etc/device.properties` (variable resolution), `/version.txt` (production detection), and `/opt/.rebootFlag` (reboot-flag file written with `0` before reboot-style resets).

#### Scenario: Reboot-style reset
- **WHEN** a `FACTORY`, `COLD`, `USERFACTORY`, or reboot-enabled warehouse reset or `WAREHOUSE_CLEAR` runs
- **THEN** `0` is written to `/opt/.rebootFlag` before the reset script is invoked

## Architecture / Design

- Plugin identity: callsign `org.rdk.Warehouse`, interface version 1.0.0, no autostart, `Platform` precondition.
- The plugin is hosted by `Warehouse` (in-process) and delegates to `WarehouseImplementation` (out-of-process, `libWPEFrameworkWarehouseImplementation.so`), created within 5000 ms during activation.
- `resetDevice` runs the reset on a background worker; a new request waits for the previous worker to finish.
- Notification observers registered with the implementation receive `resetDone` events.
- Reset operations delegate to `/lib/rdk/deviceReset.sh`; `internalReset` uses `/rebootNow.sh`.

### High-level architecture diagram

```mermaid
flowchart LR
    Client[JSON-RPC / COM-RPC client] -->|Thunder transport| W[Warehouse plugin\nin-process]
    W -->|IWarehouse| I[WarehouseImplementation\nout-of-process]
    I -->|Job via worker pool| N[Notification observers\nIWarehouse::INotification]
    N -->|resetDone| W
    W -->|JSON-RPC event| Client
    I -->|background reset thread| S[/lib/rdk/deviceReset.sh\n/rebootNow.sh/]
    I -->|reads| F[/lib/rdk/wh_api_5.conf\n/etc/device.properties\n/version.txt/]
```

### Component / module mapping

| Component | Responsibility | Code |
|---|---|---|
| `Warehouse` | Thunder `IPlugin` + `JSONRPC` host. Creates the implementation (5000 ms), registers the JSON-RPC methods and the notification sink, and deactivates the plugin when the remote connection dies (`Initialize`, `Deinitialize`, `Information`, `Deactivated`). | `plugin/Warehouse.h`, `plugin/Warehouse.cpp` |
| `Warehouse::Notification` | Receives `resetDone` and remote-connection notifications on behalf of the plugin. | `plugin/Warehouse.h` |
| `WarehouseImplementation` | `Exchange::IWarehouse` implementation: `InternalReset`, `IsClean`, `LightReset`, `ResetDevice`, observer `Register`/`Unregister`, reset scripts (`process*Reset`, `processWH*`), reboot flag and SD card path helpers. | `plugin/WarehouseImplementation.h`, `plugin/WarehouseImplementation.cpp` |
| `WarehouseImplementation::Job` | Worker-pool job that delivers an event to all observers (`Create`, `Dispatch`). | `plugin/WarehouseImplementation.h` |
| Reset worker | Background thread that runs the reset selected by `resetType` (`WareHouseResetIARM`). | `plugin/WarehouseImplementation.cpp` |
| Module | Thunder module name declaration. | `plugin/Module.h`, `plugin/Module.cpp` |
| Configuration | Callsign, autostart, precondition and implementation root. | `plugin/Warehouse.config`, `plugin/Warehouse.conf.in` |

## External Interfaces

The interface is `Exchange::IWarehouse`, exposed over JSON-RPC (`org.rdk.Warehouse.1.<method>`) and COM-RPC.

| Method | Input parameters | Output |
|---|---|---|
| `internalReset` | `passPhrase` (string) | `success` (bool), `error` (string) |
| `isClean` | `age` (integer, seconds; -1 reports every existing entry) | `clean` (bool), `files` (string list), `success` (bool), `error` (string) |
| `lightReset` | none | `success` (bool), `error` (string) |
| `resetDevice` | `suppressReboot` (bool), `resetType` (string: `COLD`, `FACTORY`, `USERFACTORY`, `WAREHOUSE_CLEAR`, other) | `success` (bool), `error` (string) |

| Event | Parameters |
|---|---|
| `resetDone` | `success` (bool), `error` (string) |

Notification registration is through `Register` / `Unregister` on the `IWarehouse::INotification` interface.

Example JSON-RPC request:

```json
{"jsonrpc": "2.0", "id": 1, "method": "org.rdk.Warehouse.1.resetDevice", "params": {"suppressReboot": true, "resetType": "WAREHOUSE_CLEAR"}}
```

The call returns `success=true` once the request is accepted; completion is reported through `resetDone`.

Device files: `/lib/rdk/deviceReset.sh`, `/rebootNow.sh`, `/lib/rdk/wh_api_5.conf`, `/etc/device.properties`, `/version.txt`, `/opt/.rebootFlag`.

## Performance

No quantitative performance goals are defined. The following time-related behavior is specified by the requirements above:

- The implementation SHALL be created within 5000 ms during activation, otherwise activation fails.
- `resetDevice` returns before the reset completes, so caller latency does not include the reset duration; a new request waits for the previous reset worker to finish.
- `isClean` cost depends on the number of paths in `/lib/rdk/wh_api_5.conf` and the entries they match.

No performance tests exist and no results are tracked; see Open Queries.

## Security

- Threat addressed: unintended or unauthorized invocation of the destructive `internalReset` on a deployed device.
- `internalReset` MUST be given the exact pass phrase `FOR TEST PURPOSES ONLY` and SHALL be refused on production images (see the "Internal reset authorization" and "Internal reset blocked on production images" requirements).
- Failures are returned as `success=false` with `error` (`incorrect pass phrase`, `version is PROD`) and no reset is performed.
- Validation: the L1 test `internalResetFailPassPhrase` verifies the pass-phrase rejection (see Conformance Testing & Validation).
- No other authentication or authorization is defined by this spec; access control for the remaining methods is left to the Thunder framework. See Open Queries.

## Versioning & Compatibility

- Interface version 1.0.0; the plugin is registered with `API_VERSION_NUMBER_MAJOR`, `API_VERSION_NUMBER_MINOR` and `API_VERSION_NUMBER_PATCH` in `plugin/Warehouse.cpp`, and the JSON-RPC methods are addressed with major version `1` (`org.rdk.Warehouse.1`).
- Builds without IARM Bus support degrade as described in "Behavior without IARM Bus support".
- Compatibility: the spec follows the implementation, which differs from `Warehouse.md` in places (see References). No backward or forward compatibility guarantee is defined beyond the version number.
- Migration: no upgrade or migration path is defined; no change to the interface is introduced by this spec.

## Conformance Testing & Validation

Automated tests live under `Tests/` and run in CI through `.github/workflows/L1-tests.yml`, `.github/workflows/L2-tests.yml` and `.github/workflows/tests-trigger.yml`.

| Level | File | Tests and the requirements they exercise |
|---|---|---|
| L1 | `Tests/L1Tests/tests/test_Warehouse.cpp` | `registeredMethods` (plugin methods registered); `ColdFactoryResetDevice`, `FactoryResetDevice`, `UserFactoryResetDevice`, `UserFactoryResetDeviceFailure`, `WarehouseClearResetDevice`, `WarehouseClearResetDeviceNoResponse`, `GenericResetDevice`, `GenericResetDeviceNoResponse` (reset device types, reboot suppression, `resetDone`); `internalResetFailPassPhrase`, `internalResetScriptFail`, `internalReset` (internal reset); `lightResetScriptFail`, `lightReset` (light reset); `isClean` (clean check) |
| L1 | `Tests/L1Tests/tests/test_UtilsFile.cpp` | `createFolder_createFile_moveFile_verifyFile` (file utility helpers) |
| L2 | `Tests/L2Tests/tests/Warehouse_L2Test.cpp` | JSON-RPC and COM-RPC variants (`COMRPC_Warehouse_*` and `Warehouse_*`) of `internalReset`, `LightReset`, `iscleanTest`, `Cold_Factory`, `Factory_ResetDevice`, `UserFactory_ResetDevice` (and `_Failure`), `Clear_ResetDevice`, `Clear_True_ResetDone`, `Generic_ResetDevice` |

- Documentation for running and interpreting the tests is in `Tests/README.md` (run locally with `act` against `.github/workflows/tests-trigger.yml`).
- Results: each L1, L2 and L2 out-of-process job reports pass or fail in the CI workflow run; a failing job fails the check.
- Validation criterion: a requirement is validated when its scenarios pass in the L1 and L2 jobs. Scenarios not listed above (for example the production-image block and the missing `/version.txt` case) have no dedicated test; see Open Queries.

## Covered Code
- plugin/Warehouse.h:
    - Warehouse::Warehouse
    - Warehouse::~Warehouse
    - Warehouse::Initialize
    - Warehouse::Deinitialize
    - Warehouse::Information
    - Warehouse::Deactivated
- plugin/Warehouse.cpp:
    - Warehouse::Warehouse
    - Warehouse::~Warehouse
    - Warehouse::Initialize
    - Warehouse::Deinitialize
    - Warehouse::Information
    - Warehouse::Deactivated
- plugin/WarehouseImplementation.h:
    - WarehouseImplementation::Register
    - WarehouseImplementation::Unregister
    - WarehouseImplementation::InternalReset
    - WarehouseImplementation::IsClean
    - WarehouseImplementation::LightReset
    - WarehouseImplementation::ResetDevice
    - WarehouseImplementation::ResetDone
    - WarehouseImplementation::dispatchEvent
    - WarehouseImplementation::Dispatch
    - WarehouseImplementation::processColdFactoryReset
    - WarehouseImplementation::processFactoryReset
    - WarehouseImplementation::processWHReset
    - WarehouseImplementation::processWHResetNoReboot
    - WarehouseImplementation::processWHClear
    - WarehouseImplementation::processWHClearNoReboot
    - WarehouseImplementation::processUserFactoryReset
    - WarehouseImplementation::resetWarehouseRebootFlag
    - WarehouseImplementation::getSDCardMountPath
    - WarehouseImplementation::InitializeIARM
    - WarehouseImplementation::DeinitializeIARM
    - WarehouseImplementation::dsWareHouseOpnStatusChanged
    - WarehouseImplementation::processWareHouseReset
    - WarehouseImplementation::Job::Create
    - Create
- plugin/WarehouseImplementation.cpp:
    - WarehouseImplementation::WarehouseImplementation
    - WarehouseImplementation::~WarehouseImplementation
    - WarehouseImplementation::Register
    - WarehouseImplementation::Unregister
    - WarehouseImplementation::InitializeIARM
    - WarehouseImplementation::DeinitializeIARM
    - WarehouseImplementation::ResetDone
    - WarehouseImplementation::InternalReset
    - WarehouseImplementation::IsClean
    - WarehouseImplementation::LightReset
    - WarehouseImplementation::ResetDevice
    - WarehouseImplementation::dispatchEvent
    - WarehouseImplementation::Dispatch
    - WarehouseImplementation::processColdFactoryReset
    - WarehouseImplementation::processFactoryReset
    - WarehouseImplementation::processWHReset
    - WarehouseImplementation::processWHClear
    - WarehouseImplementation::processWHClearNoReboot
    - WarehouseImplementation::processWHResetNoReboot
    - WarehouseImplementation::processUserFactoryReset
    - WarehouseImplementation::resetWarehouseRebootFlag
    - WarehouseImplementation::getSDCardMountPath
    - WareHouseResetIARM
    - isFileExistsAndOlderThen
    - formatIARMResult
- plugin/Warehouse.config:
    - Plugin configuration (callsign, autostart, precondition)
- plugin/Warehouse.conf.in:
    - Plugin configuration (callsign, autostart, precondition)
- Tests/L2Tests/tests/Warehouse_L2Test.cpp:
    - WaitForRequestStatus
    - Warehouse_L2Test::WaitForRequestStatus
    - CreateWarehouseInterfaceObject
    - Warehouse_L2Test::CreateWarehouseInterfaceObject

---

## Open Queries
- Conformance Testing & Validation: no dedicated tests were found for the production-image block of `internalReset`, the missing `/version.txt` scenario, or the `resetDone` submission-failure scenarios; confirm whether they are needed.
- Performance: no performance goals, tests or results exist; confirm whether any are expected for `isClean` or the reset worker.
- Security: confirm whether the methods other than `internalReset` need explicit access control, and whether a formal threat model is required.
- Versioning & Compatibility: confirm the compatibility policy and migration path for future interface versions.
- `processWareHouseReset` is declared in `plugin/WarehouseImplementation.h` but no definition was found in `plugin/WarehouseImplementation.cpp`; confirm whether it is unused.
- `Warehouse.md` and the implementation differ in several places (see `openspec/changes/document-warehouse-baseline/proposal.md`); the spec follows the implementation.

## References
- openspec/changes/document-warehouse-baseline/proposal.md
- openspec/changes/document-warehouse-baseline/specs/warehouse/spec.md

## Change History
- [2026-12-22] - openspec-templater - Restructured to match spec template.
- [2026-12-22] - openspec-coverage follow-up - Added architecture diagram and component mapping, interface tables and example, performance/security/versioning/conformance content, and Covered Code entries for previously orphaned symbols.
