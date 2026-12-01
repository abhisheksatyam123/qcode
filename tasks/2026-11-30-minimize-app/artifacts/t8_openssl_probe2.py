# Retry: a few more free Zen models over OpenSSL (python urllib). No key involved (public).
import json, ssl, time, urllib.request, urllib.error, random, string
b62 = string.digits + string.ascii_uppercase + string.ascii_lowercase
def sid(): return 'ses_' + format(int(time.time()*1000)*4096, '012x')[-12:] + ''.join(random.choice(b62) for _ in range(14))
for model in ['big-pickle', 'mimo-v2.6-flash-free', 'nemotron-3.5-lightning-free', 'hy4-flash-free', 'seaglass-alpha-free']:
    h = {'User-Agent': 'opencode/latest/2.0.29/cli', 'x-opencode-client': 'cli', 'Authorization': 'Bearer public',
         'x-opencode-project': 'global', 'x-opencode-session': sid(), 'x-opencode-session-id': sid(),
         'x-session-affinity': sid(), 'Content-Type': 'application/json'}
    body = json.dumps({'model': model, 'messages': [{'role': 'user', 'content': 'hi'}], 'max_tokens': 5, 'stream': False}).encode()
    try:
        with urllib.request.urlopen(urllib.request.Request('https://opencode.ai/zen/v1/chat/completions', data=body, headers=h, method='POST'), timeout=60) as r:
            st, raw = r.status, r.read()
    except urllib.error.HTTPError as e:
        st, raw = e.code, e.read()
    print(f'[zen-free {model}] HTTP {st}: {raw[:160].decode("utf-8","replace")}')
