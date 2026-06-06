# NODES Release Notes
All notable changes to this project will be documented in this file.

The format of this file is based on [Keep a Changelog](https://keepachangelog.com/), and this project adheres to [Semantic Versioning](https://semver.org/).

## Version [1.5.0], Fri Jun 19, 2026
This version corresponds to the OmpSs-2 2026.06 release. It introduces further fixes to the `taskiter` construct and a `nodes-info` command, as well as several bug fixes and general improvements.

### Added
- A `nodes-info` command that provides runtime version information.

### Fixed
- Fixed several bugs in the `taskiter` construct.
- Use system CPU ids for reduction affinities.


## Version [1.4.0], Tue Oct 28, 2025
This version corresponds to the OmpSs-2 2025.11 release. It introduces the `taskiter` construct and the NODES configuration file as well as several bug fixes and general improvements.

### Added
- Re-implementation of the newly optimized `taskiter` construct.
- Improve usability by swapping to the use of a configuration file (`nodes.toml`) instead of environment variables.
- Add the option to build NODES with AddressSanitizer.
- Add an internal parallelization mechanism within NODES. Currently only leveraged through the `taskiter` construct.

### Changed
- Deprecate `NODES_OVNI`. Although it currently overrides the new configuration file, it will be removed in a future release.
- Improve and move the documentation currently found within the `README` to a separate documentation folder.

### Fixed
- Fixed memory leaks related to the `TaskMetadata` class, `Taskloops`, dependencies, and `SpawnFunctions`.
- Fixed bugs regarding reductions which yielded wrong values in some scenarios.


## Version [1.3.0], Fri 15 Nov, 2024
This version corresponds to the OmpSs-2 2024.11 release. It introduces support for Coroutines as well as several bug fixes and improvements related to the build system.

### Added
- Introduce support for Coroutines.

### Fixed
- Fix immediate successor logic from within busy threads.
- Fix wrong header include order the build system affecting NODES' installation.


## Version [1.2.0], Wed May 15, 2024
This version corresponds to the OmpSs-2 2024.05 release. It introduces several bug fixes and general improvements related to the nOS-V, ALPI, and ovni API integrations.

### Added
- Use proper nOS-V labels, depending on the API's current call.
- Use `ovni_thread_require` to request NODES model.

### Changed
- Improve error-handling of nOS-V return codes.
- Require ovni version 1.5.0 or greater.

### Fixes
- Fix non-descriptive task labels in ovni instrumentation by generating placeholders.
- Fix a priority-clause related bug that caused executions to end abruptly.
- Fix (through a temporary TLS solution) ALPI interoperability issues.


## Version [1.1.0], Wed Nov 22, 2023
This version corresponds to the OmpSs-2 2023.11 release. It introduces a major refactor of the `taskiter` construct along with many fixes for issues regarding the same construct and performance improvements.

### Added
- Refactor of the implementation of the `taskiter` feature, focused on fixing issues with the past implementation and improving its performance.
- Use the updated `attach`/`detach` from nOS-V 2.0.

### Changed
- Drop support for nOS-V versions older than 2.0.
- Improve and simplify the configuration step.

### Fixed
- Fix issues regarding the order of linkage with several libraries by reordering nOS-V to be a first level dependency.
- Avoid neglecting custom user compilation flags when configuring.
- Fix several issues with the discovery of the ovni library.


## Version [1.0.1], Wed Jul 25, 2023
The 1.0.1 version of NODES introduces minor patches regarding documentation and incorrect parameters when using external libraries.

### Changed
- Improve the `ovni` usage documentation within the README.

### Fixed
- Fix several minor errors regarding the ovni instrumentation and the tags used in nOS-V API calls.


## Version [1.0.0], Wed May 28, 2023
This version corresponds to the OmpSs-2 2023.05 release. It is the first release of NODES, and implements the base infrastructure of the runtime, which is built on top of nOS-V. This runtime implements the `taskiter` construct and leverages directed task graphs (DCTG) to optimize the execution of iterative applications.

[1.4.0]: https://github.com/bsc-pm/nodes/releases/tag/version-1.4
[1.3.0]: https://github.com/bsc-pm/nodes/releases/tag/version-1.3
[1.2.0]: https://github.com/bsc-pm/nodes/releases/tag/version-1.2
[1.1.0]: https://github.com/bsc-pm/nodes/releases/tag/version-1.1
[1.0.1]: https://github.com/bsc-pm/nodes/releases/tag/version-1.0.1
[1.0.0]: https://github.com/bsc-pm/nodes/releases/tag/version-1.0
