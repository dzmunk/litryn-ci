# Private paired engine artifacts, regenerated after each successful link, with the interface
# version the reader was built with (ABI, from cli/inspection_abi.h).
file(SHA256 "${ROOT}/litryn_inspection.mjs" js)
file(SHA256 "${ROOT}/litryn_inspection.wasm" wasm)
file(WRITE "${ROOT}/litryn_inspection.json"
    "{\"version\":1,\"packet\":16,\"abi\":${ABI},\"javascript\":\"${js}\",\"wasm\":\"${wasm}\"}\n")
