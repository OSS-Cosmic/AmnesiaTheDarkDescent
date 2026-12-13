sse2neon (https://github.com/DLTcollab/sse2neon), commit 3b70b3727edc9a151c113814129258c3423a771c.
Single-header SSE->NEON translation used by MathLib (ml.h) on ARM64 (macOS).
MathLib's own CMake fetches it from master; it is vendored here for the premake build.
