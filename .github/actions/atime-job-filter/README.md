# Atime Job Filter Action

A Node.js 24 GitHub Action that uses GitHub Actions OIDC to request an Atime evaluation, skip the business job when allowed, and upload accessed files after a successful business run. Collection, platform detection, atime reset, and HTTP handling are implemented inside the Action; the entry point is `src/main.mjs`.

## Quick start

The caller job needs `id-token: write`. Start with `enforce: 'false'` and enable skipping only after evaluations and uploads work correctly. The real service trusts `push` and `pull_request` events; `workflow_dispatch` is supported.

```yaml
permissions:
  contents: read
  id-token: write

steps:
  - uses: actions/checkout@v4
    with:
      persist-credentials: false

  - name: Check
    id: check
    # Local Action reviewed with this repository commit.
    uses: ./.github/actions/atime-job-filter
    with:
      phase: check
      server: https://api.example.com
      project: my-project
      audience: https://api.example.com
      job-key: build:${{ matrix.os }}
      config-files: |
        package.json
        build.config.ts
      target-branch: main
      enforce: 'false'

  - name: Snapshot
    id: snapshot
    if: steps.check.outputs.should-run != 'false' && steps.check.outputs.context-path != ''
    uses: ./.github/actions/atime-job-filter
    with:
      phase: snapshot
      context-path: ${{ steps.check.outputs.context-path }}

  - name: Build
    id: build
    if: steps.check.outputs.should-run != 'false'
    run: npm run build

  - name: Collect
    if: success() && steps.build.outcome == 'success' && steps.snapshot.outputs.context-path != ''
    uses: ./.github/actions/atime-job-filter
    with:
      phase: collect
      context-path: ${{ steps.snapshot.outputs.context-path }}
```

If `actions/checkout` uses a `path:` such as `lynx`, prefix the local Action path accordingly (for example, `./lynx/.github/actions/atime-job-filter`).

`config-files` must be repository paths that stay inside the workspace without symlink escapes. Its digest is a length-prefixed SHA-256 over sorted paths, independent of input order; the Action includes its own `src/` files in the digest so behavior changes invalidate old history. `workspace` defaults to `GITHUB_WORKSPACE`.

## Inputs

| Input | Description |
| --- | --- |
| `phase` | `check` (default), `snapshot`, or `collect`. |
| `server` | API base URL; HTTPS is required except for literal `http://127.0.0.1` in tests. |
| `project` | Atime project key; required by `check` and inherited through context later. |
| `audience` | OIDC audience; required by `check` and inherited through context later. |
| `job-key` | Stable job identity; include matrix dimensions. |
| `config-files` | Newline-separated configuration paths defining the job. |
| `ca-file` | Optional PEM CA bundle added to the default trusted roots. |
| `checkout` | `sha` (default), `head`, or `merge`; `head` is for PR head checkouts. |
| `workspace` | Checkout directory; defaults to `GITHUB_WORKSPACE`. |
| `reset-atime` | Whether to reset file atimes before the business step; default `true`. |
| `exclude` | Newline-separated extra collection path globs. |
| `context-path` | Private context path from the previous phase; required by `snapshot`/`collect`. |
| `target-branch` | Comparison target; defaults to PR base branch or push branch. PRs must use the base branch; custom targets are push-only. |
| `enforce` | Allow a valid service SKIP to skip the business step; default `false`. |
| `timeout-ms` | Total per-request HTTP timeout, 100–30000 ms; default `5000`. |
| `reuse-artifact` | On an enforced SKIP, require a verified matched historical access record and expose its run metadata; default `false`. |

## Outputs

`should-run`, `decision`, `would-be-decision`, `enforced`, `fail-open`, `reason-code`, `evaluation-id`, `config-revision`, `context-path`, `matched-run-id`, `matched-run-attempt`, `matched-checkout-sha`, `uploaded`, `complete`, `files-accessed`, `record-id`.

## Phase contract

- **check**: Validates inputs, GitHub context, HEAD, and config digest; obtains an OIDC token; POSTs `/api/v1/projects/{project}/evaluations`. It outputs `should-run=false` without creating context only when `enforce: 'true'` and the response is a strictly consistent ENFORCE SKIP; otherwise the job runs. When `reuse-artifact` is true, an enforced SKIP additionally requires a verified historical access record; otherwise the check runs normally and creates context for fallback collection. Artifact storage is checked by the downstream download step. HTTP errors, timeouts, and inconsistent responses fail open, but a valid local context and token still produce a context path for later history collection.
- **snapshot**: Revalidates context, workspace, HEAD, and config; detects atime support, resets atime when required, scans the workspace, and writes `snapshot.json.zst` (mode `0600`) plus `context-snapshot.json` in the context directory. It does not use OIDC or call the API.
- **collect**: Verifies the context and snapshot hash, reads the snapshot, collects atime changes, obtains a new OIDC token, and POSTs `/api/v1/projects/{project}/access-records` as JSON compressed with zstd (`Content-Encoding: zstd`). Invalid context or snapshot data fails open without uploading. Incomplete collections still upload a `complete: false` record; upload failures fail open and never affect the business result.

Context lives in a private `0700` directory under `RUNNER_TEMP`, with `0600` files bound to the workspace, repository identity, run/attempt/job, config digest, inputs, and snapshot hash. Later phases revalidate these fields, and explicit identity inputs must match the context. Tokens are sent only in HTTP headers and never logged or stored; errors map to bounded codes such as `HTTP_500`, `REQUEST_TIMEOUT`, `INVALID_RESPONSE`, and `CONTEXT_MISMATCH` without response bodies.

## Collector behavior

- Supports Linux and macOS. Linux reads `/proc/self/mountinfo`; macOS reads `mount` output, matching the longest mount point for filesystem and atime mode.
- Supported modes: Linux `relatime` / `strictatime`; macOS `default` / `strictatime`. `noatime`, unknown modes, and other platforms fail open during `snapshot`. `reset-atime: false` yields a complete snapshot only on `strictatime`; on `relatime` / `default` it records `ATIME_RESET_REQUIRED`, fails open with `SNAPSHOT_INCOMPLETE`, and removes the snapshot.
- Default excludes are `.git` and `.atime-job-filter`; additional globs support `*`, `?`, `[...]`, and path-component prefixes. Symlinks and non-regular files are skipped.
- With `reset-atime: true`, the runner's standard `touch -a` moves atime to an old timestamp while verifying that `dev`/`ino`/`size`/`mtime` are unchanged and the hard-link count is one; exact mtime is preserved. Reset failures or missing standard `touch` mark the snapshot incomplete and fail open.
- Scans at most 2,000,000 regular files by default; scan errors, the limit, and reset failures are recorded as diagnostics and make the result incomplete.
- `collect` compares current atime with the snapshot baseline: increased atime counts as accessed; missing or non-regular files are conservatively counted as accessed. Backward atime, read failures, or platform changes mark the collection incomplete, omit the file list, and upload only `complete: false`.

## Security

- HTTPS is required except for literal `http://127.0.0.1`; userinfo, query strings, and hashes are rejected, and redirects are not followed.
- Responses must be `application/json` and at most 64 KiB; oversized, malformed, timeout, TLS, and connection failures map to bounded error codes.
- Evaluation responses must match request identity fields and consistent `policy_mode` / `decision` / `enforced` / `fail_open` values; access-record responses must return a valid record ID, status, and file count.
- Uploads, context files, and logs never include tokens, private keys, or response bodies; logs contain only phases and diagnostic codes.

## Local development

Requires Node.js 24 or newer. The Action has no runtime or test dependencies.

```bash
npm test
```
