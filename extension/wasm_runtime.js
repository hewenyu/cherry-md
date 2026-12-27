(() => {
  if (globalThis.CherryWasmEngine) {
    return;
  }

  const encoder = new TextEncoder();
  const decoder = new TextDecoder("utf-8");

  let instancePromise = null;
  let wasmExports = null;

  function createWasiImports(getMemory) {
    const view = () => new DataView(getMemory().buffer);
    const bytes = () => new Uint8Array(getMemory().buffer);
    return {
      wasi_snapshot_preview1: {
        proc_exit(code) {
          throw new Error("Cherry-MD WASM exited with code " + code);
        },
        fd_write(_fd, iovsPtr, iovsLen, nwrittenPtr) {
          const dv = view();
          let written = 0;
          for (let i = 0; i < iovsLen; i++) {
            written += dv.getUint32(iovsPtr + i * 8 + 4, true);
          }
          dv.setUint32(nwrittenPtr, written, true);
          return 0;
        },
        fd_read(_fd, _iovsPtr, _iovsLen, nreadPtr) {
          view().setUint32(nreadPtr, 0, true);
          return 0;
        },
        fd_close() {
          return 0;
        },
        fd_seek(_fd, _offset, _whence, newOffsetPtr) {
          view().setBigUint64(newOffsetPtr, 0n, true);
          return 0;
        },
        fd_fdstat_get(_fd, bufPtr) {
          bytes().fill(0, bufPtr, bufPtr + 24);
          return 0;
        },
        fd_prestat_get() {
          return 8;
        },
        fd_prestat_dir_name() {
          return 8;
        },
        environ_sizes_get(countPtr, bufSizePtr) {
          const dv = view();
          dv.setUint32(countPtr, 0, true);
          dv.setUint32(bufSizePtr, 0, true);
          return 0;
        },
        environ_get() {
          return 0;
        },
        args_sizes_get(argcPtr, argvBufSizePtr) {
          const dv = view();
          dv.setUint32(argcPtr, 0, true);
          dv.setUint32(argvBufSizePtr, 0, true);
          return 0;
        },
        args_get() {
          return 0;
        },
        clock_time_get(_clockId, _precision, timePtr) {
          const ns = BigInt(Date.now()) * 1000000n;
          view().setBigUint64(timePtr, ns, true);
          return 0;
        },
        random_get(bufPtr, bufLen) {
          const dst = bytes().subarray(bufPtr, bufPtr + bufLen);
          if (globalThis.crypto && typeof globalThis.crypto.getRandomValues === "function") {
            globalThis.crypto.getRandomValues(dst);
          } else {
            for (let i = 0; i < dst.length; i++) {
              dst[i] = Math.floor(Math.random() * 256);
            }
          }
          return 0;
        },
        sched_yield() {
          return 0;
        },
        poll_oneoff() {
          return 0;
        },
      },
    };
  }

  async function instantiateEngine(options) {
    const opts = options || {};
    let memoryRef = null;
    const imports = createWasiImports(() => memoryRef);

    let instantiated;
    if (opts.wasmBinary) {
      instantiated = await WebAssembly.instantiate(opts.wasmBinary, imports);
    } else {
      const wasmUrl =
        opts.wasmUrl ||
        (globalThis.chrome &&
        globalThis.chrome.runtime &&
        typeof globalThis.chrome.runtime.getURL === "function"
          ? globalThis.chrome.runtime.getURL("cherry_engine.wasm")
          : "cherry_engine.wasm");
      const resp = await fetch(wasmUrl);
      if (!resp.ok) {
        throw new Error("Failed to load cherry_engine.wasm (HTTP " + resp.status + ")");
      }
      const rawBuf = await resp.arrayBuffer();
      instantiated = await WebAssembly.instantiate(rawBuf, imports);
    }

    const instance = instantiated.instance || instantiated;
    const exp = instance.exports;
    memoryRef = exp.memory;

    if (typeof exp._initialize === "function") {
      exp._initialize();
    }
    const ok = exp.cherry_init();
    if (!ok) {
      const errPtr = exp.cherry_output_ptr();
      const errLen = exp.cherry_output_len();
      const msg = errLen > 0
        ? decoder.decode(new Uint8Array(exp.memory.buffer, errPtr, errLen))
        : "WASM engine initialization failed";
      exp.cherry_clear_output();
      throw new Error(msg);
    }
    wasmExports = exp;
    return exp;
  }

  async function ensureReady(options) {
    if (wasmExports) {
      return wasmExports;
    }
    if (!instancePromise) {
      instancePromise = instantiateEngine(options).catch((err) => {
        instancePromise = null;
        wasmExports = null;
        throw err;
      });
    }
    return await instancePromise;
  }

  async function getHealth(options) {
    const exp = await ensureReady(options);
    const weightBytes = Number(exp.cherry_weight_bytes());
    return {
      status: "ok",
      mode: "wasm-local",
      article: {
        ready: true,
        weight_source: "math_cherry_v6.sxm · WASM INT8",
        weight_bytes: weightBytes,
      },
    };
  }

  async function analyze(html, url, options) {
    const opts = options || {};
    const exp = await ensureReady(opts);
    const htmlBytes = encoder.encode(String(html || ""));
    const urlBytes = encoder.encode(String(url || ""));

    let htmlPtr = 0;
    let urlPtr = 0;
    try {
      htmlPtr = exp.cherry_alloc(htmlBytes.length);
      urlPtr = exp.cherry_alloc(urlBytes.length);
      if (htmlBytes.length > 0) {
        new Uint8Array(exp.memory.buffer, htmlPtr, htmlBytes.length).set(htmlBytes);
      }
      if (urlBytes.length > 0) {
        new Uint8Array(exp.memory.buffer, urlPtr, urlBytes.length).set(urlBytes);
      }

      const now = () =>
        globalThis.performance && typeof globalThis.performance.now === "function"
          ? globalThis.performance.now()
          : Date.now();
      const t0 = now();
      const ok = exp.cherry_analyze(
        htmlPtr,
        htmlBytes.length,
        urlPtr,
        urlBytes.length,
        opts.includeSnapshot ? 1 : 0
      );
      const elapsedMs = Math.max(0.001, now() - t0);

      const outPtr = exp.cherry_output_ptr();
      const outLen = exp.cherry_output_len();
      const rawJson = decoder.decode(new Uint8Array(exp.memory.buffer, outPtr, outLen));
      exp.cherry_clear_output();

      const parsed = JSON.parse(rawJson);
      if (!ok) {
        throw new Error(parsed.error || "Cherry-MD WASM analysis failed");
      }
      parsed.engine_latency_ms = Number(elapsedMs.toFixed(3));
      return parsed;
    } finally {
      if (htmlPtr) exp.cherry_free(htmlPtr);
      if (urlPtr) exp.cherry_free(urlPtr);
    }
  }

  function resetForTests() {
    instancePromise = null;
    wasmExports = null;
  }

  globalThis.CherryWasmEngine = {
    ensureReady,
    getHealth,
    analyze,
    resetForTests,
  };
})();
