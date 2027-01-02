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
        // PAUSE=1 npx cf deploy --mode ... pauses new races. Races under way finish.
        // Deploy again without it to reopen. Keep staging paused between tests.
        ONLINE: bindings.text(process.env.PAUSE === "1" ? "0" : "1"),
        // Daily request units for new rooms. See src/budget.js before raising it.
        // Staging shares the account, so it gets a small share.
        DAY_UNITS: bindings.text(staging ? "6000" : "24000"),
        MONTH_UNITS: bindings.text(staging ? "40000" : "745000"),
        // Tests of the unreleased v1 protocol: V1=1 npx cf deploy --mode staging
        V1: bindings.text(staging && process.env.V1 === "1" ? "1" : "0"),
        // Signs room codes. Set once with --secrets-file, see README.
        CODE_KEY: bindings.secret(),
        // Raise when older games can no longer race fairly with new ones.
        MIN_CLIENT: bindings.text("1"),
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
