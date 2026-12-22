## ADDED Requirements

### Requirement: Manifest regeneration authenticates the snapshot indexes
Regenerating the manifest SHALL verify every snapshot package index it reads against pinned signing keys for the
Ubuntu archive and the toolchain PPA, and SHALL write no manifest when any index fails verification. The digests taken
from the indexes become the manifest that every portable build trusts.

#### Scenario: Indexes verify
- **WHEN** the manifest is regenerated and every snapshot index is signed by its pinned key
- **THEN** the manifest is written

#### Scenario: Index fails verification
- **WHEN** a snapshot index is unsigned or signed by a key other than the pinned one
- **THEN** regeneration exits non-zero, reports the verification failure, and writes no manifest

### Requirement: Permanent download failures are not retried
Acquisition SHALL fail promptly, naming the package, when a download fails with a client error that retrying cannot
fix. It SHALL keep retrying transient failures (timeouts, request timeout, rate limiting, and server errors) with
bounded backoff.

#### Scenario: Package not found
- **WHEN** the archive answers a package request with HTTP 404 or 403
- **THEN** acquisition fails after that single request without waiting to retry

#### Scenario: Transient server error
- **WHEN** the archive answers a package request with a server error and later succeeds
- **THEN** acquisition retries with backoff and completes
