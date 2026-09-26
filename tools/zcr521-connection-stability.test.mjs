import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createBridge, loadConfig } from './zcr521-softap-bridge.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const fx = (name) => path.join(here, 'fixtures', 'zcr521-bridge', name);
function offlineEnv(overrides = {}) {
  return {
    ZCR521_TRANSPORT: 'auto',
    ZCR521_USB_FALLBACK_ENABLED: '0',
    ZCR521_LAN_HOST: '192.168.1.23',
    ZCR521_SOFTAP_DISCOVERY_FIXTURE: fx('softap-fail.json'),
    ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-ok.json'),
    ZCR521_LAN_PROBE_FIXTURE: fx('probe-ok.txt'),
    ZCR521_ADB_FIXTURE: fx('adb-devices-single.txt'),
    ZCR521_MEMBRIDGE_REPAIR_ENABLED: '0',
    ...overrides,
  };
}

test('USB auto fallback can be disabled without changing transport mode', () => {
  const config = loadConfig(offlineEnv());
  assert.equal(config.transportMode, 'auto');
  assert.equal(config.usbFallbackEnabled, false);
  const health = createBridge(config).healthPayload(true);
  assert.equal(health.usb_fallback_enabled, false);
  assert.deepEqual(health.transport_legs, ['softap', 'lan']);
});

test('existing callers retain the default USB fallback policy', () => {
  assert.equal(loadConfig({}).usbFallbackEnabled, true);
});

test('network-only auto still falls back from SoftAP to configured LAN', async () => {
  const bridge = createBridge(loadConfig(offlineEnv()));
  assert.equal((await bridge.resolveEndpoint()).transport, 'lan');
});

test('network-only auto stays offline instead of selecting available USB', async () => {
  const bridge = createBridge(loadConfig(offlineEnv({
    ZCR521_LAN_DISCOVERY_FIXTURE: fx('lan-fail.json'),
  })));
  await assert.rejects(() => bridge.resolveEndpoint(), (error) => {
    assert.match(error.message, /SoftAP:/);
    assert.match(error.message, /LAN:/);
    assert.doesNotMatch(error.message, /USB|ADB/);
    return true;
  });
});

test('hidden launcher waits for the child and returns its exit status', () => {
  const vbs = fs.readFileSync(path.join(here, 'start-zcr521-softap-bridge.vbs'), 'utf8');
  assert.match(vbs, /exitCode\s*=\s*shell\.Run\(command,\s*0,\s*True\)/i);
  assert.match(vbs, /WScript\.Quit\s+exitCode/i);
});

test('hidden launcher is not pinned to a disposable agent runtime cache', () => {
  const vbs = fs.readFileSync(path.join(here, 'start-zcr521-softap-bridge.vbs'), 'utf8');
  assert.doesNotMatch(vbs, /codex-runtimes/i);
});
