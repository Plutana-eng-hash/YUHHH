# Frost-Cli Cloudflare authentication

This Worker is the authentication service used by the Windows client at
`frost-cli-auth.bu1ttickler69420.workers.dev`.

It supports **administrator sign-in only**. There is no registration endpoint,
account database, or public account-creation flow. Credentials are read only
from Cloudflare Worker secrets and are never committed to this repository.

## Configure the existing Cloudflare Worker

In the Cloudflare dashboard, open **Workers & Pages → frost-cli-auth → Settings
→ Variables and Secrets**. Add these as **Secrets** (not plaintext variables):

- `ADMIN_USERNAME` — administrator login name
- `ADMIN_PASSWORD` — administrator password
- `AUTH_SECRET` — a separate random signing secret of at least 32 random bytes

Alternatively, from a trusted terminal logged into the correct Cloudflare
account, run:

```sh
npx wrangler secret put ADMIN_USERNAME
npx wrangler secret put ADMIN_PASSWORD
npx wrangler secret put AUTH_SECRET
npx wrangler deploy
```

Enter the values when Wrangler prompts. Do not put secret values in this file,
GitHub Actions, source code, or commit messages. Keep the Worker name and
Cloudflare account's workers.dev subdomain aligned with the hostname compiled
into `src/main.cpp`.

## API

- `GET /health` — service health check; returns no credentials.
- `POST /login` — accepts JSON `{"username":"...","password":"..."}`.
  Successful authentication returns a signed 12-hour token.
- All other routes, including `/register`, return 404.

The Worker applies a best-effort per-isolate login attempt limit. Also enable a
Cloudflare rate-limiting rule for `POST /login` in the dashboard for a durable,
edge-enforced limit across Worker instances.

## Important

Changing this repository does not deploy the Worker or change secrets already
stored in Cloudflare. After setting the three secrets, deploy this Worker to the
same service hostname. The app's client code does not contain the password.
