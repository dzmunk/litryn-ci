# Private paired engine artifacts, regenerated after each successful link.
file(SHA256 "${ROOT}/litryn_inspection.mjs" js)
file(SHA256 "${ROOT}/litryn_inspection.wasm" wasm)
file(WRITE "${ROOT}/litryn_inspection.json"
    "{\"version\":1,\"packet\":16,\"bridge\":13,\"javascript\":\"${js}\",\"wasm\":\"${wasm}\"}\n")
