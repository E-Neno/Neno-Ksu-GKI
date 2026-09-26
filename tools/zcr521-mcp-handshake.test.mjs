import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { postMcpHandshake } from './zcr521-mcp-handshake.mjs';

async function run(handler, options = {}) {
  const server = http.createServer(handler);
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  try {
    return await postMcpHandshake({ endpoint: { host: '127.0.0.1', port: server.address().port },
      path: '/mcp', headers: { accept: 'application/json, text/event-stream' },
      body: Buffer.from('{"jsonrpc":"2.0","id":7,"method":"initialize"}'),
      expectedId: 7, timeoutMs: 1000, ...options });
  } finally {
    await new Promise((resolve) => { server.close(resolve); server.closeAllConnections(); });
  }
}

test('internal SSE initialize resolves on its matching event without waiting for EOF', async () => {
  const result = await run((req, res) => {
    req.resume();
    res.writeHead(200, { 'content-type': 'text/event-stream', 'mcp-session-id': 'sse-1' });
    res.write(': keepalive\r\n\r\ndata: {"jsonrpc":"2.0","method":"notifications/progress"}\r\n\r\n');
    const payload = Buffer.from('event: message\r\ndata: {"jsonrpc":"2.0",\r\ndata: "id":7,"result":{"name":"恢复"}}\r\n\r\n');
    const split = payload.indexOf(Buffer.from('恢')) + 1;
    res.write(payload.subarray(0, split));
    setTimeout(() => res.write(payload.subarray(split)), 10);
  });
  assert.equal(result.rpc.result.name, '恢复');
  assert.equal(result.headers['mcp-session-id'], 'sse-1');
});

test('internal JSON initialize preserves RPC error for caller validation', async () => {
  const result = await run((req, res) => {
    req.resume();
    res.writeHead(200, { 'content-type': 'application/json' });
    res.end('{"jsonrpc":"2.0","id":7,"error":{"code":-32603,"message":"fixture"}}');
  });
  assert.equal(result.rpc.error.code, -32603);
});

test('initialize response with a different RPC id is rejected', async () => {
  await assert.rejects(run((req, res) => {
    req.resume();
    res.writeHead(200, { 'content-type': 'application/json' });
    res.end('{"jsonrpc":"2.0","id":8,"result":{}}');
  }), /missing matching/);
});

test('invalid initialize JSON is rejected', async () => {
  await assert.rejects(run((req, res) => {
    req.resume();
    res.writeHead(200, { 'content-type': 'application/json' }).end('{');
  }), /invalid JSON/);
});

test('heartbeat activity cannot extend the absolute handshake deadline', async () => {
  await assert.rejects(run((req, res) => {
    req.resume();
    res.writeHead(200, { 'content-type': 'text/event-stream' });
    const interval = setInterval(() => res.write(': heartbeat\n\n'), 10);
    res.once('close', () => clearInterval(interval));
  }, { timeoutMs: 80 }), /handshake timeout/);
});

test('oversized initialize response is rejected within its bound', async () => {
  await assert.rejects(run((req, res) => {
    req.resume();
    res.writeHead(200, { 'content-type': 'application/json' }).end('x'.repeat(257));
  }, { maxBytes: 256 }), /too large/);
});

test('initialized notification completes on HTTP 202 without waiting for a body', async () => {
  const result = await run((req, res) => {
    req.resume();
    res.writeHead(202).flushHeaders();
  }, { expectedId: undefined });
  assert.equal(result.status, 202);
});
