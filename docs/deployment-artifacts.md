# Internal field-alpha deployment artifacts

Foundation CI reuses its tested Spring Boot executable JAR and **app/dist**;
**dist-signed is never published for this environment**. Both PWA builds and
their browser tests remain. Vite emits build.json with full GITHUB_SHA and the
compiled policy. The candidate manifest binds JAR, PWA, Flyway SQL and Java bytecode checksums,
FIELD_ALPHA_PHONE_CLOCK, full SHA, Foundation run ID and attempt. The artifact
contains application outputs only; host configuration and credentials are absent.

A candidate is not approved for deployment. `deployment.yml` runs trusted
default-branch code after main push CI completion. `github.py` requires successful
completed runs **and every job** from ci.yml, esp32.yml (all variants),
offline-auth.yml, local-issuer.yml and windows-idf-tools.yml for the exact SHA.
The small issuer/wrapper checks now run for every main push to make this contract
unambiguous; PR path filters remain. No Maven/Node build is repeated. New mandatory
CI workflows must be added to the approval policy and trigger together.

Only then is deployment-approved-<SHA> published, referring to the original
candidate's immutable artifact ID and GitHub SHA-256 digest. Pull clients also
require the approval run to have completed successfully. Earlier failures,
skipped jobs, PR/fork runs, pending runs and changed rerun attempts fail closed.
Re-running only some failed jobs may leave no candidate for the current attempt;
rerun the complete Foundation workflow to recreate that attempt's tested bundle.

Actions Artifacts are retained for 30 days. This avoids a registry/runtime,
per-commit Releases, and duplicate payload uploads. Downloads require a dedicated
fine-grained token restricted to this repository with Actions read (implicit
Metadata read). No host credential is present in GitHub Actions. After expiration,
existing host releases remain usable, but a fresh host needs a new successful
main CI build/approval. Token expiry/revocation fails closed and is visible in the
host service journal. Artifact limits/billing remain the repository owner's
responsibility. A GitHub App installation token is an alternative for operators
who need automated credential renewal.

## Independent installation

Use the [public prerequisites and local setup](../README.md#running-locally).
You can build from source without Actions credentials or private documentation.

1. Check out one reviewed commit. Run `./mvnw verify` in `backend/` and
   `npm ci` followed by `npm run build` in `app/`. Set `GITHUB_SHA` to the
   full commit for the PWA build receipt. Pair the executable JAR from
   `backend/target/` with `app/dist/` from that checkout. These defaults use
   field-alpha phone time. For a release, follow the [signed-time gates](issue195-default-clock-policy.md#deliberate-signed-utc--release-path)
   across firmware, backend (Spring profile `release`) and PWA
   (`npm run build:release`). The pull pipeline below accepts only field-alpha.
2. Provision a persistent PostgreSQL database (18.6 in Compose) with a
   dedicated non-superuser owner. Set `DB_URL` (JDBC), `DB_USER` and
   `DB_PASSWORD` through protected runtime configuration. Allow schema creation
   and DDL in `public` for Flyway. Keep the configured search path. Spring
   applies migrations at startup before Hibernate validates the schema.
   Review migrations and back up existing data before starting a new JAR.
3. Set `MEDIA_STORAGE_DIR` to a persistent private directory writable by the
   backend. Configure persistent [issuer keys and firmware pin](local-onboarding.md)
   with `ISSUER_PRIVATE_PKCS8_B64` and `ISSUER_PUBLIC_SPKI_B64`. Keep secrets
   out of PWA builds. Follow [first account bootstrap](bootstrap.md) and
   remove bootstrap credentials after setup.
4. Run `java -jar backend.jar` as an unprivileged user with the executable
   renamed to `backend.jar`. Restrict the backend port (`PORT`, default 8080)
   to your proxy. Serve the PWA output as the static root using the
   [HTTPS rules below](#same-origin-serving-and-acceptance). Verify
   `/api/v1/health`, `/build.json` and authenticated access before use.
   Back up [photos and database together](cat-photos.md), protect issuer
   backups separately and test recovery in isolation.

## Pull client contract

[MiezMerker scripts/deployment](../scripts/deployment/) is authoritative.
For host integration, select a reviewed full MiezMerker commit SHA. Export
`pull.py`, `artifacts.py` and `github.py` together from that Git tree. In a
separate integration PR, record the source SHA and compare all three Git
blob IDs with `git ls-tree <sha>:scripts/deployment` (avoid checkout line
ending conversion). Run the deployment tests below on Linux and verify the
effective service selects those same bytes in an isolated environment.
Review migration and rollback compatibility before separate operator approval.
Never track a moving branch or replace the running client automatically.

`scripts/deployment/pull.py` runs unprivileged with project/environment JSON
configuration and a systemd `LoadCredential` token. It downloads no source and
invokes no Maven, npm, TypeScript, containers or Nix builds. Ordinary app updates
only stop/start the configured application service.

For optional Linux polling run `python3 scripts/deployment/pull.py settings.json --poll`
with `LoadCredential=github-token:<protected-token-path>`. Supply a protected
JSON object with these keys (see [client](../scripts/deployment/pull.py)).

- `repository` (owner/repo), `root` (dedicated writable deployment directory),
  `systemctl` (absolute executable path) and `service` (application unit).
  Limit service control to that unit. Run its JAR from `current/backend.jar`.
- `health_url` and `receipt_url` (absolute HTTPS URLs for the two probes above),
  optionally `ca_file` for a trusted CA bundle.
- `operation_lock` (pre-created file openable for read/write by all lock users),
  `migration_approvals` (root-controlled directory) and `backup_guard`
  (trusted executable that fails on missing, wrong or stale backup media).
  Use absolute paths outside releases. Keep settings, guard and approvals
  outside deploy-user control.

Each environment has a separate root containing releases/<full-SHA>, current,
state.json, an interruption journal and verified staging metadata. A shared
root-owned lock serializes deployments with consistent DB/media backups. Static
files and the JAR switch together after full digest, per-file checksum,
completeness, variant and commit verification. A durable transaction precedes
stop/switch/start. Success requires both application health and the PWA build
receipt through the configured HTTPS origin. Only then is state.json updated.
Unchanged/quarantined versions cause no downloads or restarts. Offline GitHub
leaves the running application intact. Verified staging survives migration holds
without repeated downloads; interrupted partial downloads are discarded.

The client keeps current, previous and one extra verified release (maximum
512 MiB expanded each), plus one bounded download. It refuses a download below
2 GiB free. Garbage collection only touches recognized SHA directories beneath
that environment's releases; no database, photo or credential paths are touched.
Malformed/failed versions are quarantined (32 recent failures retained).

## Flyway and rollback

Unchanged migration checksums allow ordinary automatic application updates.
Every changed migration set, including initial deployment, requires a root-owned
local approval tied to candidate SHA, previous database schema fingerprint, new
fingerprint, explicit rollback compatibility, a successful backup within 24 hours,
an expiry, and a live backup/USB guard. Modified or removed applied migrations are
always rejected. Incompatible/destructive migrations require a separate operator
procedure; **do not grant a compatibility approval to bypass that procedure**.

Under the operation lock, have a trusted operator write
`<migration_approvals>/<full-sha>.json` in a root-owned directory. Use a
root-owned regular file without group or other write access. Include `sha`,
`from_schema` (database high-water fingerprint, JSON null on first install),
`to_schema` (candidate manifest fingerprint), `rollback_compatible` (true only
after review), `backup_completed_at` and `expires_at` (Unix seconds).
Release the lock before polling again.

Java migration classes and their helpers under `BOOT-INF/classes/db/migration/`
participate in the schema fingerprint, including V22. Updating a legacy SQL-only
host requires updating the pull-client tooling before the next deployment;
the old verifier safely rejects the more complete candidate. The first complete
fingerprint needs a fresh local backup/compatibility approval even when existing
Java bytecode is identical. Review the installed JAR and actual Flyway history
when adopting it. Changed/removed Java bytecode from the admitted JAR is rejected,
and database high-water fingerprints take precedence over older application code.
Legacy bundles remain verifiable only as already admitted compatible rollback
targets; they cannot be accepted as new candidates by the updated client.

On failed start/health or interrupted activation, the previous admitted compatible
application is restored and checked, and the bad SHA is quarantined. On initial
failure the application remains stopped. Database high-water migration checksums
are retained conservatively even after application rollback: Flyway and data are
never rolled back by changing the JAR. If recovery itself fails, the transaction
remains for operator intervention. Existing PostgreSQL, photos and issuer keys
are always persistent and external to releases. Schema equality alone is not
proof of semantic data compatibility; review app/data contract changes as well.
After a possibly applied migration, an older compatibility approval cannot justify
another step back to an even older application. That rollback stays blocked.
Interrupted activation is recovered even when ordinary polling is held.

For an operator rollback, invoke the configured client with `--rollback` as its
dedicated deploy user. It acquires the same operation lock, verifies the recorded
compatible previous release, atomically selects it, checks health, updates state,
quarantines the replaced SHA and holds polling. `--resume` explicitly resumes
polling; quarantined SHAs stay excluded. Never simply swap the symlink while
leaving state.json inconsistent. Database high-water marks remain unchanged.
Backups are for separate recovery, never automatically restored over a live DB.

## Same-origin serving and acceptance

The reverse proxy must forward /api, /api/**, /admin, /admin/**, /error and the
backend's root admin JS/CSS resources without stripping prefixes. Only current/public is a
static root. Explicit PWA routes get the SPA shell; missing assets and unknown
paths return 404. Hashed assets can be immutable; shell, sw.js, build.json and
stable assets must revalidate. Keep Secure/HttpOnly/SameSite session cookies,
CSRF and trusted reverse-proxy handling. The PWA retains prompt service-worker
registration, with no skipWaiting, clientsClaim or forced page reload added.
Do not install a local CA on clients as part of this pipeline. Publishing
artifacts never grants ingress or activates production.

Focused executable coverage: `python -m unittest discover -s scripts/tests -p
test_deployment.py -v` (all host cases execute on Linux in CI). It covers identity,
variant, archive traversal/link rejection, every CI gate, PR/fork rejection,
attempt changes, checksum failure, initial/update/no-change, download interruption,
outage, health rollback, durable recovery, quarantine and migration holds.

## Internal field-alpha test instance

Only authorized operators can access the following private DevTerm operations
documents for our own field-alpha test instance. Independent installations
do not need them.

- [Deployment runbook](https://github.com/Grodahn/DevTerm/blob/main/docs/deployment.md#miezmerker-test-betreiben)
- [Backup integration](https://github.com/Grodahn/DevTerm/blob/main/docs/backup-restore.md#miezmerker-datenkonsistenz)
- [Caddy routing](https://github.com/Grodahn/DevTerm/blob/main/docs/services/caddy.md#miezmerker-routing)

The [DevTerm live comparison](https://github.com/Grodahn/DevTerm/issues/8#issuecomment-7647986157) records the active
release and the health and build responses observed on the host.
Reboot, authenticated Caddy/admin sessions, BLE continuity and
populated-database/photo recovery must be reported UNVERIFIED until performed.
