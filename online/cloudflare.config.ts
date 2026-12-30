import { bindings, defineConfig, exports } from "cf/config";

// Only an explicit production mode can target the public game service.
export default defineConfig(({ mode }) => {
  const staging = mode !== "production";
  const name = staging ? "nitro-rift-races-stage" : "nitro-rift-races";
  return {
    worker: {
      name,
      entrypoint: "./src/index.js",
      compatibilityDate: "2026-12-30",
      workersDev: true,
      previewUrls: false,
      exports: {
        Room: exports.durableObject({ storage: "sqlite" }),
        Queue: exports.durableObject({ storage: "sqlite" }),
      },
      env: {
        STAGING: bindings.text(staging ? "1" : "0"),
        ROOMS: bindings.durableObject({ worker: name, exportName: "Room" }),
        QUEUE: bindings.durableObject({ worker: name, exportName: "Queue" }),
        LIMITER: bindings.rateLimit({ namespace: staging ? "7390821" : "7390822", simple: { limit: 24, period: 60 } }),
      },
      observability: {
        enabled: true, redactQueryString: true, headSamplingRate: 0.01,
        logs: { enabled: true, invocationLogs: false },
        // Invitations from old staging clients can appear in paths. Retain no request traces.
        traces: { enabled: false },
      },
    },
  };
});
