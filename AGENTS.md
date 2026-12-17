# Project instructions

Read [PROJECT_SPEC.md](PROJECT_SPEC.md) before changing the project. The owner has authorized continuous implementation and offline testing. Physical iPod writes require separate explicit approval.

Preserve the host iTunes installation, Apple components, registry values, services, system settings, original library and source media. Keep research and test outputs inside the project. Use synthetic or local copied fixtures, and keep personal data, proprietary Apple files, and device backups out of Git and external services. The one exception the owner approved is Apple's official VoiceOver Kit installer in `third_party/apple-voiceover-kit/`; the release in `dist/` may also carry the portable VoiceOver runtime, which stays out of Git. Never launch iTunes automatically during inspection.

Write code, comments, and technical documentation in English. Keep [HANDOFF.md](HANDOFF.md) current with actual verification and remaining work. The runtime stack is C++17 and Win32 Common Controls, built with CMake and the project-local LLVM-MinGW during development. Development-only probes do not become runtime dependencies.
