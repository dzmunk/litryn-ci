# Run only after linking, so the configuration is bound to the produced binary.
file(SHA256 "${WORKER}" worker_sha256)
file(READ "${CONFIG}" configuration)
file(WRITE "${WORKER}.build.json" "{\"workerSha256\":\"${worker_sha256}\",\"configuration\":${configuration}}\n")
