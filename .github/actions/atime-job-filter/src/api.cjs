'use strict';

const fs = require('node:fs');
const http = require('node:http');
const https = require('node:https');
const tls = require('node:tls');
const { zstdCompressSync } = require('node:zlib');
const { ActionError } = require('./errors.cjs');
const { projectURL } = require('./protocol.cjs');

const MAX_RESPONSE_BODY = 64 * 1024;

function defaultCAs() {
  const certificates = [];
  try {
    if (typeof tls.getCACertificates === 'function') {
      certificates.push(...tls.getCACertificates('default'));
      for (const certificate of tls.getCACertificates('system')) {
        if (!certificates.includes(certificate)) certificates.push(certificate);
      }
    }
  } catch {}
  if (!certificates.length) certificates.push(...tls.rootCertificates);
  return certificates;
}

function requestJSON({ url, method = 'POST', headers, body, timeoutMs, caFile, maxResponseBody = MAX_RESPONSE_BODY }) {
  return new Promise((resolve, reject) => {
    let settled = false;
    let timer;
    let req;
    const succeed = value => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      resolve(value);
    };
    const fail = code => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      try { req?.destroy(); } catch {}
      reject(new ActionError(code));
    };
    const options = { method, headers, agent: false };
    if (url.protocol === 'https:') {
      const ca = defaultCAs();
      if (caFile) {
        try { ca.push(fs.readFileSync(caFile, 'utf8')); }
        catch { fail('INVALID_INPUT'); return; }
      }
      options.ca = ca;
    }
    const transport = url.protocol === 'https:' ? https : http;
    try {
      req = transport.request(url, options, res => {
        const status = res.statusCode || 0;
        if (status === 409) {
          res.resume();
          fail('REQUEST_CONFLICT');
          return;
        }
        if (status !== 200 && status !== 201) {
          res.resume();
          fail(`HTTP_${status}`);
          return;
        }
        const contentType = String(res.headers['content-type'] || '').toLowerCase();
        if (contentType.split(';', 1)[0].trim() !== 'application/json') {
          res.resume();
          fail('INVALID_RESPONSE');
          return;
        }
        const chunks = [];
        let size = 0;
        res.on('data', chunk => {
          if (settled) return;
          size += chunk.length;
          if (size > maxResponseBody) {
            fail('INVALID_RESPONSE');
            return;
          }
          chunks.push(chunk);
        });
        res.on('end', () => {
          if (settled) return;
          let parsed;
          try { parsed = JSON.parse(Buffer.concat(chunks).toString('utf8')); }
          catch { fail('INVALID_RESPONSE'); return; }
          succeed(parsed);
        });
        res.on('aborted', () => fail('REQUEST_FAILED'));
        res.on('error', () => fail('REQUEST_FAILED'));
      });
    } catch {
      fail('REQUEST_FAILED');
      return;
    }
    req.on('upgrade', () => fail('INVALID_RESPONSE'));
    req.on('error', () => fail('REQUEST_FAILED'));
    timer = setTimeout(() => fail('REQUEST_TIMEOUT'), timeoutMs);
    try { req.end(body); } catch { fail('REQUEST_FAILED'); }
  });
}

function requestHeaders(token, idempotencyKey, extra = {}) {
  return {
    Authorization: `Bearer ${token}`,
    'Content-Type': 'application/json',
    Accept: 'application/json',
    'Idempotency-Key': idempotencyKey,
    ...extra,
  };
}

async function createEvaluation({ server, project, token, payload, idempotencyKey, timeoutMs, caFile }) {
  const url = projectURL(server, project, 'evaluations');
  return requestJSON({
    url,
    headers: requestHeaders(token, idempotencyKey),
    body: JSON.stringify(payload),
    timeoutMs,
    caFile,
  });
}

async function createAccessRecord({ server, project, token, payload, idempotencyKey, timeoutMs, caFile }) {
  const url = projectURL(server, project, 'access-records');
  const body = zstdCompressSync(Buffer.from(JSON.stringify(payload), 'utf8'));
  return requestJSON({
    url,
    headers: requestHeaders(token, idempotencyKey, { 'Content-Encoding': 'zstd' }),
    body,
    timeoutMs,
    caFile,
  });
}

async function getAccessRecord({ server, project, token, recordId, timeoutMs, caFile }) {
  if (typeof recordId !== 'string' || !/^[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}$/.test(recordId)) {
    throw new ActionError('INVALID_RESPONSE');
  }
  const url = projectURL(server, project, 'access-records');
  url.pathname += '/' + recordId;
  return requestJSON({
    url,
    method: 'GET',
    headers: { Authorization: `Bearer ${token}`, Accept: 'application/json' },
    timeoutMs,
    caFile,
  });
}

module.exports = {
  createEvaluation, createAccessRecord, getAccessRecord, MAX_RESPONSE_BODY,
};
