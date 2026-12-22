"""A minimal webOS TV: TLS websocket on port 3001 while it is on, nothing but wake-on-LAN while it is off."""
import asyncio, json, os, ssl, subprocess, threading, time
import websockets

MAC = bytes.fromhex("001122334455")
KEY = "0123456789abcdef0123456789abcdef"


class FakeTv:
    def __init__(self, workdir, port=3001, bits=1024):
        self.on, self.port, self.log, self.wol = False, port, [], 0
        self.answer_power_off = True
        self.ignore_next = False  # do not answer the next TLS handshake
        cert, key = os.path.join(workdir, "tv.crt"), os.path.join(workdir, "tv.key")
        # a small key on purpose: some TVs have certificates that OpenSSL 3 rejects by default
        subprocess.run(["openssl", "req", "-x509", "-newkey", f"rsa:{bits}", "-nodes", "-subj", "/CN=tv", "-keyout", key,
                        "-out", cert], check=True, capture_output=True)
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.set_ciphers("DEFAULT@SECLEVEL=0")
        self.ctx.load_cert_chain(cert, key)
        self.loop = asyncio.new_event_loop()
        threading.Thread(target=self.loop.run_forever, daemon=True).start()
        asyncio.run_coroutine_threadsafe(self._listen_wol(), self.loop).result()

    def count(self, what):
        return sum(1 for _, x in self.log if x == what)

    def set_power(self, on):
        asyncio.run_coroutine_threadsafe(self._set_power(on), self.loop).result()

    def close(self):
        self.set_power(False)
        self.loop.call_soon_threadsafe(self.udp.close)
        time.sleep(0.05)

    async def _set_power(self, on):
        if on == self.on:
            return
        self.on = on
        if on:
            self.inner = await websockets.serve(self._client, "127.0.0.1", self.port + 10, ssl=self.ctx)
            self.server = await asyncio.start_server(self._forward, "0.0.0.0", self.port)
        else:
            self.server.close()
            self.inner.close()
        self.log.append((time.monotonic(), "ON" if on else "OFF"))

    async def _forward(self, reader, writer):
        if self.ignore_next:
            self.ignore_next = False
            self.log.append((time.monotonic(), "IGNORED"))
            await reader.read()
            writer.close()
            return
        up_reader, up_writer = await asyncio.open_connection("127.0.0.1", self.port + 10)

        async def copy(source, target):
            try:
                while data := await source.read(65536):
                    target.write(data)
                    await target.drain()
            except ConnectionError:
                pass
            target.close()
        await asyncio.gather(copy(reader, up_writer), copy(up_reader, writer))

    async def _listen_wol(self):
        tv = self

        class Wol(asyncio.DatagramProtocol):
            def datagram_received(self, data, addr):
                if data == b"\xff" * 6 + MAC * 16:
                    tv.wol += 1
                    asyncio.ensure_future(tv._set_power(True))
        self.udp, _ = await self.loop.create_datagram_endpoint(Wol, local_addr=("0.0.0.0", 9), allow_broadcast=True)

    async def _client(self, ws, *_):
        try:
            async for text in ws:
                msg = json.loads(text)  # raises if the client sent corrupted data
                reply = {"id": msg["id"], "type": "response", "payload": {"returnValue": True}}
                if msg["type"] == "register":
                    if msg["payload"].get("client-key") == KEY:
                        reply = {"type": "registered", "id": msg["id"], "payload": {"client-key": KEY}}
                    else:
                        self.log.append((time.monotonic(), "PAIRING"))
                        await ws.send(json.dumps({"id": msg["id"], "type": "response", "payload": {"pairingType": "PROMPT"}}))
                        await asyncio.sleep(0.3)
                        reply = {"type": "registered", "id": msg["id"], "payload": {"client-key": KEY}}
                    await ws.send(json.dumps(reply))
                    continue
                uri = msg["uri"].replace("ssap://", "")
                if uri.endswith("getPowerState"):
                    reply["payload"]["state"] = "Active"
                else:
                    self.log.append((time.monotonic(), uri + (" " + json.dumps(msg["payload"]) if uri == "system.launcher/launch" else "")))
                if uri == "system/turnOff" and not self.answer_power_off:
                    continue
                await ws.send(json.dumps(reply))
                if uri == "system/turnOff":
                    await asyncio.sleep(0.1)
                    await self._set_power(False)
        except websockets.ConnectionClosed:
            pass
