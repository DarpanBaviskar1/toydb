# Changelog

## [1.0.0] - 2026-11-04

### Fixed
- **amfns.c**: Removed stray duplicate block (lines 26-103) that was left from refactoring
- **am.c**: Fixed tempPage layout bug - child pointers now at correct offset
- **amsearch.c**: Fixed brace mismatches in search logic (rewrote 3 times for correctness)
- **wal.c**: CRC32 mismatch from struct padding - used `__attribute__((packed))` header
- **wal.c**: Recovery offset used `sizeof()` instead of `WAL_HEADER_SIZE` - fixed
- **amfns.c**: Bulk load 1000-page cap removed - added dynamic `AM_BulkVecEnsure`
- **benchmark.c**: Silent errors made explicit with proper error reporting

### Added
- Comprehensive benchmark harness with 7 workload sections
- Chart.js self-contained dashboard (no CDN dependencies)
- CSV/JSON output generation
- Python report generator (generate_submission.py)

### Documentation
- Updated README with complete API reference
- Added benchmark CLI reference and environment variables
- Documented design decisions and known limitations