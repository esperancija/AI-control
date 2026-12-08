import array
import json
import re
import time
import urllib.request

gateway = "http://192.168.254.117:8090"
llm = "http://192.168.254.240:8081"
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

def post(url, body, content_type):
    request = urllib.request.Request(url, body, {"Content-Type": content_type})
    return opener.open(request, timeout=100)

phrase = "\u0417\u0430\u0432\u0442\u0440\u0430 \u043c\u044b \u0432\u0441\u0442\u0440\u0435\u0442\u0438\u043c\u0441\u044f \u0443 \u0432\u043e\u043a\u0437\u0430\u043b\u0430 \u0432 \u0434\u0435\u0432\u044f\u0442\u044c \u0447\u0430\u0441\u043e\u0432."
start=time.monotonic()
with post(gateway+"/tts",json.dumps({"text":phrase}).encode(),"application/json") as r:
    pcm=r.read()
    assert r.status==200 and int(r.headers["Content-Length"])==len(pcm)
    samples=array.array("h",pcm)
    assert len(samples)>16000 and max(samples)>1000 and min(samples)<-1000
    print(f"TTS: HTTP {r.status} {len(pcm)} bytes, {len(samples)/16000:.2f}s audio in {time.monotonic()-start:.2f}s")

start=time.monotonic()
with post(gateway+"/asr",pcm,"application/octet-stream") as r:
    recognized=json.load(r)["text"]
    print(f"ASR: HTTP {r.status} in {time.monotonic()-start:.2f}s: {recognized}")
    clean=lambda s: re.sub(r"[^\w ]","",s.lower()).replace("\u0451","\u0435")
    assert clean(recognized).replace("9", "\u0434\u0435\u0432\u044f\u0442\u044c")==clean(phrase)
with post(gateway+"/asr",bytes(32000),"application/octet-stream") as r:
    assert not json.load(r)["text"]
print("Silence: empty transcript")

with opener.open(llm+"/v1/models", timeout=10) as r:
    model=json.load(r)["data"][0]["id"]
payload={"model":model,"stream":True,"messages":[{"role":"user","content":"Reply with the single word OK."}],"max_tokens":160,"chat_template_kwargs":{"enable_thinking":False}}
text=[]
with post(llm+"/v1/chat/completions",json.dumps(payload).encode(),"application/json") as r:
    for event in r:
        if not event.startswith(b"data: "):
            continue
        chunk=event[6:].strip()
        if chunk==b"[DONE]":
            break
        for choice in json.loads(chunk).get("choices",[]):
            text.append(choice.get("delta",{}).get("content") or "")
assert "ok" in "".join(text).lower(), repr(text)
print("LLM SSE: HTTP 200, model returned", "".join(text))


