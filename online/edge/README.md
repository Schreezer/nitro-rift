# Staging entry front

A free Cloudflare Pages project whose only job is to accept the player's connection on the `pages.dev` address range and hand it to the race Worker through a service binding. Rooms, tokens, limits and results stay in the Worker. `workers.dev` still works and is the game's fallback.

Deploy from this directory with a Wrangler 4 signed in to the staging account:

    npx wrangler@4 pages deploy --branch main

`main` is the Pages project's production branch, so any other branch name publishes a preview address the game does not use. Deploy the Worker first. The project was created as classic Pages with `wrangler pages project create nitro-rift-stage --production-branch main --force`. Without `--force`, current Wrangler creates a Worker on `workers.dev`, which has the routing this front avoids.

The public front is the `nitro-rift-online` project. Deploy it the same way from `../edge-live`, after the production Worker.
