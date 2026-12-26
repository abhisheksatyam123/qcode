// Scripted OpenAI-compatible model. Lead: new -> new (must be refused) -> resume -> failing run -> fresh background.
import { appendFileSync } from 'fs';
const log = process.env.LLM_LOG!;
let first = '';
const call = (args: any) => ({ args });
Bun.serve({ port: 9193, idleTimeout: 60, async fetch(req) {
  if (new URL(req.url).pathname.endsWith('/models')) return Response.json({ data: [{ id: 'fake-model' }] });
  const b: any = await req.json();
  const txt = (m: any) => typeof m.content === 'string' ? m.content : JSON.stringify(m.content);
  const sys = b.messages.filter((m: any) => m.role === 'system').map(txt).join('\n');
  const rest = b.messages.filter((m: any) => m.role !== 'system');
  const isSub = sys.includes('You are a subagent working for');
  let text = '', tool: any = null;
  if (isSub) {
    const users = rest.filter((m: any) => m.role === 'user').map(txt);
    appendFileSync(log, JSON.stringify({ sub: true, users }) + '\n');
    if (users.at(-1).includes('BOOM')) return Response.json({ error: { message: 'bad request from fake model' } }, { status: 400 });
    if (users.at(-1).includes('BACKGROUND')) await Bun.sleep(5000);
    text = 'Report. I have seen ' + users.length + ' instruction(s).';
  } else {
    const results = rest.filter((m: any) => m.role === 'tool').map(txt);
    appendFileSync(log, JSON.stringify({ lead: true, tools: !!b.tools, last: results.at(-1) }) + '\n');
    if (results.length) first ||= (results[0].match(/ses_\w+/) || [''])[0];
    const steps = [
      call({ prompt: 'FIRST job: map the session code in detail', description: 'Map session code' }),
      call({ prompt: 'Second job about sessions', description: 'Session follow-up' }),
      call({ prompt: 'SECOND job: now add the index', task_id: first }),
      call({ prompt: 'BOOM', description: 'Job that fails', fresh: true }),
      call({ prompt: 'BACKGROUND review', description: 'Independent review', fresh: true, background: true }),
    ];
    if (b.tools && results.length < steps.length) tool = steps[results.length].args; else text = 'All jobs delegated.';
  }
  const tc = tool && [{ index: 0, id: 'call_' + Math.random().toString(36).slice(2), type: 'function', function: { name: 'task', arguments: JSON.stringify(tool) } }];
  const usage = { prompt_tokens: 10, completion_tokens: 5, total_tokens: 15 };
  const fin = tc ? 'tool_calls' : 'stop';
  if (!b.stream) return Response.json({ id: 'x', object: 'chat.completion', model: 'fake-model', usage, choices: [{ index: 0, finish_reason: fin, message: { role: 'assistant', content: text || null, ...(tc ? { tool_calls: tc } : {}) } }] });
  const ch = (delta: any, f: any = null) => 'data: ' + JSON.stringify({ id: 'x', object: 'chat.completion.chunk', model: 'fake-model', choices: [{ index: 0, delta, finish_reason: f }], ...(f ? { usage } : {}) }) + '\n\n';
  return new Response(ch(tc ? { role: 'assistant', tool_calls: tc } : { role: 'assistant', content: text }) + ch({}, fin) + 'data: [DONE]\n\n', { headers: { 'content-type': 'text/event-stream' } });
}});
