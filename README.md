# lynx-c-demo

Small HTTP microservice in plain C, traced with the Datadog
[dd-trace-cpp C binding](https://github.com/DataDog/dd-trace-cpp/tree/main/binding/c).
Built for a Datadog APM demo for Lynx.

Endpoints: `/health`, `/orders` (child DB span), `/slow` (~1.5s), `/error` (500 + error span).

## Prerequisites (macOS)

```sh
brew install cmake curl
# Docker Desktop for the Datadog Agent
```

## Run

```sh
# 1. Start the Datadog Agent (API key stays in your shell, never in git)
export DD_API_KEY=<your key>
docker compose up -d

# 2. Build the tracer + app
make tracer
make

# 3. Run the app
DD_SERVICE=lynx-c-demo DD_ENV=demo ./lynx-c-demo

# 4. Generate traffic
for i in $(seq 1 20); do curl -s localhost:8080/orders; curl -s localhost:8080/health; done
curl -s localhost:8080/slow
curl -s localhost:8080/error
```

Then open Datadog > APM > Services > `lynx-c-demo` (env `demo`).

## Security

Never commit the API key. `.env` is git-ignored; use `.env.example` as a template.
