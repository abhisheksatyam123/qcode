// Control: identical requests via Bun (BoringSSL TLS stack). Key read at runtime, never printed.
import { readFileSync } from "fs";
import { homedir } from "os";
const cfg = JSON.parse(readFileSync(`${homedir()}/.config/opencode/opencode.json`, "utf8"));
const key: string = cfg.provider["opencode-go"].options.apiKey;
const sid = () => "ses_" + Math.floor(Date.now() * 4096 + Math.random() * 4096).toString(16).padStart(12, "0").slice(-12) + "ABCDEFGHIJKLMN".slice(0, 0) + Array.from({length:14},()=> "abcdefghijklmnopqrstuvwxyz0123456789"[Math.floor(Math.random()*36)]).join("");
async function call(label: string, url: string, bearer: string, body?: unknown) {
  const h: Record<string,string> = { "User-Agent": "opencode/latest/2.0.29/cli", "x-opencode-client": "cli",
    Authorization: "Bearer " + bearer, "x-opencode-project": "global", "x-opencode-session": sid(),
    "x-opencode-session-id": sid(), "x-session-affinity": sid(), Accept: "application/json" };
  if (body !== undefined) h["Content-Type"] = "application/json";
  const t0 = Date.now();
  const r = await fetch(url, { method: body === undefined ? "GET" : "POST", headers: h,
    body: body === undefined ? undefined : JSON.stringify(body) });
  const text = (await r.text()).split(key).join("[KEY]");
  console.log(`[${label}] ${r.status} in ${Date.now()-t0}ms ${text.length} chars: ${text.slice(0,240).replace(/\n/g," ")}`);
}
await call("bun-go-models", "https://opencode.ai/zen/go/v1/models", key);
await call("bun-go-chat", "https://opencode.ai/inference/go/v1/chat/completions", key,
  { model: "deepseek-v4.1-flash", messages: [{ role: "user", content: "hi" }], max_tokens: 5, stream: false });
await call("bun-zen-free-chat", "https://opencode.ai/zen/v1/chat/completions", "public",
  { model: "deepseek-v4.1-flash-free", messages: [{ role: "user", content: "hi" }], max_tokens: 5, stream: false });
