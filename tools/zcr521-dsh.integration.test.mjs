import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import path from 'node:path';
import { pathToFileURL, fileURLToPath } from 'node:url';
import { createBridge, loadConfig } from './zcr521-softap-bridge.mjs';

// Exercise the installed DSH plugin's exported apply() and registered executor,
// not a substitute SDK client. Only the host tool registry and phone are fixtures.
const dshRoot = process.env.DSH_PROFILE_ROOT || path.join(process.env.USERPROFILE, '.dsh', 'profiles', 'web');
const dshPath = path.join(dshRoot, 'node_modules', '@deepseek-ai', 'dsh-mcp-client', 'lib', 'index.js');
const { apply } = await import(pathToFileURL(dshPath).href);
const here = path.dirname(fileURLToPath(import.meta.url));
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const listen = (server, port = 0) => new Promise((resolve, reject) => {
  server.once('error', reject);
  server.listen(port, '127.0.0.1', () => resolve(server.address().port));
});
const close = (server) => new Promise((resolve) => {
  server.close(resolve);
  server.closeAllConnections();
});

async function fixture(options = {}) {
  const sessions = new Map();
  const history = [];
  let count = 0;
  const server = http.createServer(async (req, res) => {
    let raw = '';
    for await (const chunk of req) raw += chunk;
    const msg = raw ? JSON.parse(raw) : {};
    const sid = req.headers['mcp-session-id'];
    history.push({ method: req.method, rpc: msg.method, id: msg.id, sid, raw, headers: req.headers });
    const reply = (result, newSid) => {
      res.writeHead(200, { 'content-type': 'application/json', ...(newSid ? { 'mcp-session-id': newSid } : {}) });
      res.end(JSON.stringify({ jsonrpc: '2.0', id: msg.id, result }));
    };
    if (msg.method === 'initialize') {
      const newSid = 'fixture-' + (++count);
      sessions.set(newSid, false);
      if (options.initDelay) await delay(options.initDelay);
      if (options.initError) {
        res.writeHead(200, { 'content-type': 'application/json', 'mcp-session-id': newSid });
        res.end(JSON.stringify({ jsonrpc: '2.0', id: msg.id, error: { code: -32603, message: 'fixture initialize failure' } }));
      } else reply({ protocolVersion: options.protocolVersion || msg.params.protocolVersion,
        capabilities: { tools: {} }, serverInfo: { name: 'fixture', version: '1' } }, newSid);
    } else if (!sessions.has(sid)) {
      res.writeHead(404, { 'content-type': 'text/plain' });
      res.end(options.expiryBody || 'session not found');
    } else if (req.method === 'GET') {
      res.writeHead(405).end();
    } else if (req.method === 'DELETE') {
      sessions.delete(sid);
      res.writeHead(204).end();
    } else if (msg.method === 'notifications/initialized') {
      sessions.set(sid, true);
      res.writeHead(options.initializedStatus || 202).end();
    } else if (!sessions.get(sid)) {
      res.writeHead(400).end('session not initialized');
    } else if (msg.method === 'tools/list') {
      reply({ tools: [{ name: 'probe', description: 'fixture read', inputSchema: { type: 'object' } }] });
    } else if (msg.method === 'tools/call') {
      if (options.route404) res.writeHead(404).end('route not found');
      else if (options.alwaysExpire) res.writeHead(404).end('session not found');
      else if (options.toolSse) {
        res.writeHead(200, { 'content-type': 'text/event-stream' });
        res.write('event: message\ndata: ' + JSON.stringify({ jsonrpc: '2.0', id: msg.id,
          result: { content: [{ type: 'text', text: 'ok' }] } }) + '\n\n');
      }
      else reply({ content: [{ type: 'text', text: 'ok' }] });
    } else res.writeHead(202).end();
  });
  const port = await listen(server);
  return { server, port, sessions, history };
}

async function bootBridge(upstreamPort, port = 0, options = {}) {
  const fx = (name) => path.join(here, 'fixtures', 'zcr521-bridge', name);
  const config = loadConfig({
    ZCR521_TRANSPORT: 'lan', ZCR521_LAN_HOST: '192.168.1.23',
    ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-ok.json'),
    ZCR521_LAN_PROBE_FIXTURE: fx('probe-ok.txt'),
    ZCR521_MAINTENANCE_MS: '3600000', ZCR521_MEMBRIDGE_REPAIR_ENABLED: '0',
    ...options,
  });
  const bridge = createBridge(config);
  bridge.state.cachedEndpoint = {
    transport: 'lan', host: '127.0.0.1', source: '192.168.1.6', port: upstreamPort,
    target: '127.0.0.1:' + upstreamPort, health: {},
  };
  bridge.state.cachedAt = Date.now();
  bridge.state.cachedUntil = Date.now() + 24 * 60 * 60 * 1000;
  await listen(bridge.server, port);
  return bridge;
}

async function bootDsh(url, headers = {}) {
  const registry = new Map();
  const effects = [];
  const log = [];
  const ctx = {
    root: {},
    logger: Object.fromEntries(['info', 'warn', 'error'].map((level) => [level, (s) => log.push({ level, s })])),
    tools: { register(def) { registry.set(def.name, def); return () => registry.delete(def.name); } },
    effect(fn) { effects.push(fn()); },
    get() { return undefined; },
  };
  await apply(ctx, {
    serverName: 'fixture', transport: 'streamable-http', url, headers,
    toolCallTimeoutMs: 4000, failOnStartupError: true,
    reconnect: { enabled: true, initialDelayMs: 10, maxDelayMs: 40, maxAttempts: 2 },
  });
  await delay(30); // Let the SDK's optional initial GET finish before expiry.
  return {
    registry, log,
    call: () => registry.get('mcp__fixture__probe').execute({}, { signal: AbortSignal.timeout(5000) }),
    async stop() { for (const dispose of effects.reverse()) if (typeof dispose === 'function') await dispose(); },
  };
}

for (const scenario of ['upstream expiry', 'idle eviction', 'bridge restart']) {
  test('installed DSH survives ' + scenario, { timeout: 15000 }, async () => {
    const stub = await fixture();
    let bridge = await bootBridge(stub.port);
    const port = bridge.server.address().port;
    const dsh = await bootDsh('http://127.0.0.1:' + port + '/mcp', { 'X-ZCR521-Client': 'dsh' });
    const realNow = Date.now;
    try {
      assert.equal((await dsh.call()).content[0].text, 'ok');
      stub.sessions.clear();
      if (scenario === 'bridge restart') {
        await bridge.stop();
        await delay(100); // Drain the SDK fetch pool's closed TCP connection first.
        bridge = await bootBridge(stub.port, port);
      } else if (scenario === 'idle eviction') {
        const now = realNow();
        Date.now = () => now + 31 * 60 * 1000;
      }
      const results = await Promise.all([dsh.call(), dsh.call()]);
      assert.ok(results.every((r) => r.content[0].text === 'ok'));
      assert.equal(stub.history.filter((x) => x.rpc === 'initialize').length, 2);
      assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 1);
      assert.equal(bridge.state.metrics.mcpRecoverySuccesses, 1);
      assert.equal(dsh.log.filter((x) => /reconnect/.test(x.s)).length, 0);
      assert.equal((await dsh.call()).content[0].text, 'ok');
    } finally {
      Date.now = realNow;
      await dsh.stop();
      await bridge.stop();
      await close(stub.server);
    }
  });
}

test('installed DSH does not close or reconnect on an ordinary POST 404', { timeout: 10000 }, async () => {
  const stub = await fixture({ route404: true });
  const bridge = await bootBridge(stub.port);
  const dsh = await bootDsh('http://127.0.0.1:' + bridge.server.address().port + '/mcp', { 'X-ZCR521-Client': 'dsh' });
  try {
    await assert.rejects(dsh.call(), /route not found/);
    await delay(100);
    await assert.rejects(dsh.call(), /route not found/);
    assert.equal(stub.history.filter((x) => x.rpc === 'initialize').length, 1);
    assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 0);
    assert.equal(dsh.registry.size, 1);
    assert.equal(dsh.log.length, 0);
  } finally {
    await dsh.stop();
    await bridge.stop();
    await close(stub.server);
  }
});

const rpcHeaders = { accept: 'application/json, text/event-stream', 'content-type': 'application/json',
  'mcp-protocol-version': '2025-11-25', 'mcp-session-id': 'orphan-test', 'X-ZCR521-Client': 'dsh' };
const callBody = JSON.stringify({ jsonrpc: '2.0', id: 42, method: 'tools/call', params: { name: 'probe', arguments: {} } });

async function withFixture(fn, options = {}) {
  const stub = await fixture(options);
  const bridge = await bootBridge(stub.port);
  const url = 'http://127.0.0.1:' + bridge.server.address().port + '/mcp';
  try { await fn({ stub, bridge, url }); }
  finally { await bridge.stop(); await close(stub.server); }
}

for (const excluded of ['X-ZCR521-Client', 'mcp-protocol-version']) {
  test('unknown session remains 404 without ' + excluded, async () => withFixture(async ({ stub, bridge, url }) => {
    const headers = { ...rpcHeaders }; delete headers[excluded];
    const response = await fetch(url, { method: 'POST', headers, body: callBody });
    assert.equal(response.status, 404); await response.text();
    assert.equal(stub.history.filter((x) => x.rpc === 'initialize').length, 0);
    assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 0);
  }));
}

test('orphan GET recovery strips stale event id and bridge marker, preserves current auth', async () => withFixture(async ({ stub, bridge, url }) => {
  const response = await fetch(url, { headers: { ...rpcHeaders, 'last-event-id': 'expired-event', authorization: 'Bearer fixture-current' } });
  assert.equal(response.status, 405); await response.text();
  assert.equal(response.headers.get('mcp-session-id'), 'orphan-test');
  const init = stub.history.find((x) => x.rpc === 'initialize');
  assert.equal(init.headers['mcp-protocol-version'], undefined);
  assert.equal(init.headers['mcp-session-id'], undefined);
  assert.equal(init.headers['last-event-id'], undefined);
  assert.equal(init.headers.authorization, 'Bearer fixture-current');
  assert.ok(stub.history.every((x) => !x.headers['x-zcr521-client']));
  assert.equal(stub.history.at(-1).headers['last-event-id'], undefined);
  assert.equal(bridge.state.metrics.mcpOrphanRecoveries, 1);
}));

test('expired initialized notification is acknowledged without sending it twice', async () => withFixture(async ({ stub, url }) => {
  const response = await fetch(url, { method: 'POST', headers: rpcHeaders,
    body: JSON.stringify({ jsonrpc: '2.0', method: 'notifications/initialized' }) });
  assert.equal(response.status, 202); assert.equal(await response.text(), '');
  assert.equal(stub.history.filter((x) => x.rpc === 'notifications/initialized' && x.sid !== 'orphan-test').length, 1);
}));

for (const expiryBody of [
  JSON.stringify({ message: 'route mentions session not found but is not session expiry' }),
  JSON.stringify({ jsonrpc: '2.0', id: 42, error: { code: -32603, message: 'session not found' } }),
]) {
  test('application 404 is never replayed: ' + expiryBody, async () => withFixture(async ({ stub, bridge, url }) => {
    const response = await fetch(url, { method: 'POST', headers: rpcHeaders, body: callBody });
    assert.equal(response.status, 404); assert.equal(await response.text(), expiryBody);
    assert.equal(stub.history.length, 1);
    assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 0);
  }, { expiryBody }));
}

test('a replayed request failing with session 404 is not replayed again', async () => withFixture(async ({ stub, bridge, url }) => {
  const response = await fetch(url, { method: 'POST', headers: rpcHeaders, body: callBody });
  assert.equal(response.status, 404); await response.text();
  assert.equal(stub.history.filter((x) => x.rpc === 'tools/call').length, 2);
  assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 1);
  assert.equal(bridge.state.metrics.mcpRecoveryReplays, 1);
}, { alwaysExpire: true }));

for (const failure of [{ initError: true }, { protocolVersion: '2024-11-05' }, { initializedStatus: 500 }]) {
  test('installed DSH receives shared handshake failure without tool replay: ' + JSON.stringify(failure), { timeout: 10000 }, async () => {
    const options = {};
    await withFixture(async ({ stub, bridge, url }) => {
      const dsh = await bootDsh(url, { 'X-ZCR521-Client': 'dsh' });
      try {
        Object.assign(options, failure); stub.sessions.clear();
        const outcomes = await Promise.allSettled([dsh.call(), dsh.call()]);
        assert.ok(outcomes.every((r) => r.status === 'rejected'));
        assert.equal(stub.history.filter((x) => x.rpc === 'initialize').length, 2);
        assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 1);
        assert.equal(bridge.state.metrics.mcpRecoveryFailures, 1);
        assert.equal(bridge.state.metrics.mcpRecoveryReplays, 0);
        await assert.rejects(dsh.call());
        assert.equal(stub.history.filter((x) => x.rpc === 'initialize').length, 2);
        assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 1);
        assert.ok(bridge.state.cachedEndpoint);
      } finally { await dsh.stop(); }
    }, options);
  });
}

test('installed DSH successful SSE tool response remains streamed', { timeout: 10000 }, async () => withFixture(async ({ url }) => {
  const dsh = await bootDsh(url, { 'X-ZCR521-Client': 'dsh' });
  try { assert.equal((await dsh.call()).content[0].text, 'ok'); }
  finally { await dsh.stop(); }
}, { toolSse: true }));

test('client disconnect during recovery never replays the pending tool', async () => withFixture(async ({ stub, bridge, url }) => {
  const controller = new AbortController();
  const pending = fetch(url, { method: 'POST', headers: rpcHeaders, body: callBody, signal: controller.signal });
  const outcome = pending.then(() => 'resolved', () => 'rejected');
  for (let i = 0; i < 100 && !stub.history.some((x) => x.rpc === 'initialize'); i++) await delay(5);
  assert.ok(stub.history.some((x) => x.rpc === 'initialize'));
  controller.abort();
  assert.equal(await outcome, 'rejected');
  await delay(200);
  assert.equal(stub.history.filter((x) => x.rpc === 'tools/call').length, 1);
  assert.equal(bridge.state.metrics.mcpRecoveryReplays, 0);
}, { initDelay: 100 }));

test('DELETE forwards once and removes the recovered mapping without reviving it', async () => withFixture(async ({ stub, bridge, url }) => {
  const recovered = await fetch(url, { method: 'POST', headers: rpcHeaders, body: callBody });
  assert.equal(recovered.status, 200); await recovered.text();
  const deleted = await fetch(url, { method: 'DELETE', headers: rpcHeaders });
  assert.equal(deleted.status, 204); await deleted.text();
  const headers = { ...rpcHeaders }; delete headers['X-ZCR521-Client'];
  const stale = await fetch(url, { method: 'POST', headers, body: callBody });
  assert.equal(stale.status, 404); await stale.text();
  assert.equal(stub.history.filter((x) => x.method === 'DELETE').length, 1);
  assert.equal(stub.history.filter((x) => x.rpc === 'initialize').length, 1);
  assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 1);
}));

test('oversized 404 is passed through unchanged without recovery', async () => {
  const expiryBody = 'session not found' + 'x'.repeat(1024 * 1024);
  await withFixture(async ({ bridge, url }) => {
    const response = await fetch(url, { method: 'POST', headers: rpcHeaders, body: callBody });
    assert.equal(response.status, 404); assert.equal(await response.text(), expiryBody);
    assert.equal(bridge.state.metrics.mcpRecoveryAttempts, 0);
  }, { expiryBody });
});
