# Optional native-session hosting

These scripts host server-owned native sessions. Their deployment defaults are
`https://litryn.munkworks.org`, `david@192.168.1.10`, and
`/home/david/repositories/litryn`; review them before use elsewhere. They are not
the browser-owned Wasm static-hosting route and do not describe the current live
deployment. Merging them does not deploy or restart anything. There is no Litryn
build timer, persistent service, extra account, or automatic startup after reboot.

The normal editor walkthrough is [EDITOR_QUICKSTART](../../docs/EDITOR_QUICKSTART.md).
Public visitors get separate native workers, source and Undo history. The gateway
requires both a private session cookie and the editor's capability URL. Workers
run in separate filesystem/network namespaces with resource limits. They cannot
access David's home directory or make network connections.

## Rebuild the latest master

Run this **on your workstation**, from the checkout containing these scripts:

```sh
./tools/build_server.sh
# Explicit equivalent:
./tools/build_server.sh david@192.168.1.10 /home/david/repositories/litryn
```

The workstation needs GitHub access, SSH access to the server, Git and Bash. It
fetches `origin/master` and sends that exact committed source as a Git bundle.
Local uncommitted source is not deployed. Hosting scripts come from this checkout; use the reviewed version matching the
intended deployment. No GitHub
credentials are copied to the server.

The script builds matching native worker, Wasm inspection reader and browser
assets in a new directory, then runs the existing `editor-app --suite unit` gate.
Only a successful build becomes `current`. **New visitor sessions automatically
use it**, without restarting the host. Open sessions keep their original assets.
This build gate is not the complete Chrome/Firefox release acceptance matrix.

Unused completed releases are deleted automatically after activation and when
sessions end. A release used by a live session is retained until that session
ends. Failed build products are removed while failure logs are kept. No rollback
build is retained just for history. Shared toolchains and npm caches are reused.
Do not manually delete a release while its session is active.

A normal application rebuild needs no stop/start. Changes to these hosting scripts
require a planned stop/start after users have downloaded their documents; the
running gateway keeps the hosting code it started with.

## Start, inspect and stop

Run on the server as **david**, not root:

```sh
/home/david/repositories/litryn/hosting/control.sh start
/home/david/repositories/litryn/hosting/control.sh status
/home/david/repositories/litryn/hosting/control.sh stop
```

Or from the workstation:

```sh
ssh david@192.168.1.10 /home/david/repositories/litryn/hosting/control.sh status
```

After a server reboot, run `start` manually. The approved user-lingering setting
keeps the user process manager available after logout. It does not auto-start
Litryn. Each visitor uses a temporary systemd resource scope; there is no installed
Litryn service or timer.

**Stopping discards in-memory visitor documents and Undo history.** Download work
first. Closing a browser tab alone does not immediately end its server session.
Return to the homepage to resume or explicitly end it.

## One-time server setup

This bootstrap targets the current Debian 13 x86-64 server. It uses existing GCC/
G++, CMake (at least 3.31.6), Python, Git, curl, tar/xz, make, flock, apt download,
systemd user scopes, nginx and Certbot. It installs no system packages.

The build script downloads private Node 24.18.0 and Emscripten 6.0.9 and extracts
Debian's pinned bubblewrap package under `tools/`. It verifies the archive/package
hashes and pins the SDK Git revision. It never changes global Node, shell profiles
or system compiler versions. Missing prerequisites cause an explicit build failure.
Future master changes may require corresponding toolchain/bootstrap updates.

After the first build, start the host. Review `install-nginx.sh` and the two nginx
configuration files. Then run once from the workstation:

```sh
ssh -t david@192.168.1.10 \
  'sudo bash /home/david/repositories/litryn/hosting/install-nginx.sh'
```

Enter the sudo password in your own terminal. This command:

- Adds `/etc/nginx/sites-available/litryn` and its `sites-enabled` symlink.
- Obtains a certificate for `litryn.munkworks.org` using the existing Certbot
  account; it does not modify Cloudflare DNS or another site's certificate.
- Adds `/etc/letsencrypt/renewal-hooks/deploy/litryn-nginx`, using the server's
  existing Certbot renewal scheduler.
- Runs nginx configuration checks before reload, retaining the prior Litryn
  configuration under `logs/nginx-install.*` for rollback on failure.
- Enables `loginctl enable-linger david`, as approved for logout persistence.

The gateway binds only `127.0.0.1:8790`; nginx terminates public HTTPS. HTTP redirects
to HTTPS except certificate challenges. Renewal uses the running gateway to read
challenge files under `acme/`; keep the host running for unattended renewal. No
home-directory permissions are relaxed. Ordinary nginx access logs are disabled
for this site to avoid recording private capability URLs.

## Visitor limits and saving

There are two simultaneous sessions. Each has a 768 MiB memory limit, no swap,
96-task limit and one CPU's time quota. A session expires after two hours without
server activity. Sessions and documents do not survive a host stop/reboot. There
are no server accounts or permanent server-side document saves. Use the editor's
Save As/Download, then Open to resume from a saved file. Evaluation trust remains
an explicit editor action for opened documents.

The server operator still controls this machine; session isolation is not
end-to-end encryption from its administrator. Keep the server and private
runtime dependencies maintained. An exhausted two-session host returns an explicit
busy response rather than allocating unlimited workers.

## Logs, identities and checks

```sh
root=/home/david/repositories/litryn
readlink "$root/current"
cat "$root/current/build/editor-app/manifest.json"
tail -n 80 "$root/logs/host.log"
ls -t "$root/uploads"/build.*/build.log
```

The manifest identifies the exact master commit, native worker and inspection
assets. `uploads/build.*/build.log` contains build output, including failures;
failed test evidence is retained alongside it. Session logs are under `logs/`.
Logs and small hosting-script versions are retained; the automatic cleanup targets
large unused build directories, not diagnostic records or shared toolchains.

The following real integration check temporarily needs both session slots. Run
only when no visitors are editing; it creates and closes its own sessions:

```sh
root=/home/david/repositories/litryn
"$(cat "$root/hosting/node-path")" "$root/hosting/check.mjs"
```

On the workstation, a Chrome HTTPS smoke check uses an isolated browser profile:

```sh
node tools/hosting/check_browser.mjs google-chrome
python3 -B tools/hosting/check_prune.py
```

It exercises real portal input, matching native publication, source editing,
Undo/Redo, then closes its own session. The existing Firefox
browser driver requires the repository's isolated ordinary-browser environment;
do not change desktop IBus/keyboard settings to run it.

If startup fails, read `logs/host.log` and the corresponding session log. Do not
bypass namespace/cgroup failures by running workers unsandboxed. If a build fails,
the previous `current` remains selected. If automatic reclamation reports a missing
session lease, it leaves potentially active releases intact for investigation.
