// Minimal OpenAI-compatible streaming endpoint returning a fixed markdown reply.
const reply = [
  "## Theme check", "",
  "Some **bold**, some *emphasis*, a [link](https://example.com) and `inline code`.", "",
  "> A quoted line.", "",
  "1. First item", "2. Second item", "- bullet", "",
  "```cpp", "// comment", "int main() {", "  const char* s = \"hi\";", "  return 42 + x;", "}", "```", "",
  "---", "Done."
].join("\n");
Bun.serve({ port: 9193, async fetch(req) {
  const u = new URL(req.url);
  if (u.pathname.endsWith('/models')) return Response.json({ data: [{ id: 'fake-model' }] });
  if (!u.pathname.endsWith('/chat/completions')) return new Response('nf', { status: 404 });
  const enc = new TextEncoder();
  const chunks = reply.match(/[\s\S]{1,40}/g)!;
  const body = new ReadableStream({ async start(c) {
    for (const t of chunks) c.enqueue(enc.encode('data: ' + JSON.stringify({ id: 'x', object: 'chat.completion.chunk', model: 'fake-model', choices: [{ index: 0, delta: { content: t }, finish_reason: null }] }) + '\n\n'));
    c.enqueue(enc.encode('data: ' + JSON.stringify({ id: 'x', object: 'chat.completion.chunk', model: 'fake-model', choices: [{ index: 0, delta: {}, finish_reason: 'stop' }], usage: { prompt_tokens: 10, completion_tokens: 50, total_tokens: 60 } }) + '\n\n'));
    c.enqueue(enc.encode('data: [DONE]\n\n')); c.close();
  }});
  return new Response(body, { headers: { 'content-type': 'text/event-stream' } });
}});
console.log('fake llm on 9193');
