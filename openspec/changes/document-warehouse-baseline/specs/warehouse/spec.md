# Spec Delta

## Purpose

Defines the externally observable contract of the `org.rdk.Warehouse` Thunder plugin: device reset operations, the customer-data clean check, and reset-completion notifications.

## ADDED Requirements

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
