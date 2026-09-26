#!/usr/bin/env node
/**
 * Targeted read-only probe for the zcr521 MCP bridge + gateway.
 *
 * Usage:
 *   node mcp-read-probe.mjs gateway_status
 *   node mcp-read-probe.mjs stack_status
 *   node mcp-read-probe.mjs tools        # list tool names only
 *
 * Performs the required MCP handshake (initialize -> notifications/initialized)
 * and prints only the tool result text. No write/lifecycle tool is ever invoked.
 */

import http from 'node:http';

const ENDPOINT = process.env.ZCR521_PROBE_ENDPOINT || 'http://127.0.0.1:5323/mcp-gateway';
const ACCEPT = 'application/json, text/event-stream';
const TIMEOUT_MS = 20000;

const arg = process.argv[2] || 'gateway_status';

function rpc(payload, sessionId) {
  return new Promise((resolve, reject) => {
    const body = JSON.stringify(payload);
    const headers = {
      'Content-Type': 'application/json',
      'Accept': ACCEPT,
      'Content-Length': Buffer.byteLength(body),
    };
    if (sessionId) headers['mcp-session-id'] = sessionId;

    const req = http.request(ENDPOINT, { method: 'POST', headers, timeout: TIMEOUT_MS }, (res) => {
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => {
        const raw = Buffer.concat(chunks).toString('utf8');
        resolve({ status: res.statusCode, headers: res.headers, raw });
      });
    });
    req.on('timeout', () => { req.destroy(new Error('request timeout')); });
    req.on('error', reject);
    req.write(body);
    req.end();
  });
}

function decodeSse(raw) {
  const out = [];
  for (const line of raw.split(/\r?\n/)) {
    if (!line.startsWith('data:')) continue;
    const payload = line.slice(5).trim();
    if (!payload) continue;
    try { out.push(JSON.parse(payload)); } catch { /* ignore non-JSON keepalive */ }
  }
  return out;
}

function extractText(msg) {
  if (!msg) return null;
  if (msg.error) return `ERROR ${JSON.stringify(msg.error)}`;
  const content = msg.result && msg.result.content;
  if (Array.isArray(content)) {
    return content.map((c) => (c && c.type === 'text' ? c.text : JSON.stringify(c))).join('\n');
  }
  if (msg.result && msg.result.tools) {
    return msg.result.tools.map((t) => t.name).join('\n');
  }
  return JSON.stringify(msg.result ?? null);
}

(async () => {
  console.log(`endpoint: ${ENDPOINT}`);
  const init = await rpc({
    jsonrpc: '2.0', id: 1, method: 'initialize',
    params: {
      protocolVersion: '2024-11-05',
      capabilities: {},
      clientInfo: { name: 'baseline-kernel-probe', version: '1.0.0' },
    },
  });
  const sid = init.headers['mcp-session-id'];
  console.log(`initialize: HTTP ${init.status} session=${sid || '<none>'}`);

  await rpc({ jsonrpc: '2.0', method: 'notifications/initialized', params: {} }, sid);

  const method = arg === 'tools' ? 'tools/list' : 'tools/call';
  const params = arg === 'tools' ? {} : { name: arg, arguments: {} };
  const res = await rpc({ jsonrpc: '2.0', id: 2, method, params }, sid);
  console.log(`call ${arg}: HTTP ${res.status}`);
  const msgs = decodeSse(res.raw);
  if (!msgs.length) {
    try { msgs.push(JSON.parse(res.raw)); } catch { console.log(res.raw.slice(0, 4000)); return; }
  }
  for (const m of msgs) {
    const text = extractText(m);
    if (text) console.log(text);
  }
})().catch((err) => {
  console.error(`probe failed: ${err.message}`);
  process.exitCode = 1;
});
