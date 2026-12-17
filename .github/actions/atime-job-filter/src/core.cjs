'use strict';

const crypto = require('node:crypto');
const fs = require('node:fs');
const http = require('node:http');
const https = require('node:https');
const os = require('node:os');

const MAX_OIDC_RESPONSE = 64 * 1024;
const OIDC_TIMEOUT_MS = 15000;

function toCommandValue(value) {
  if (value === null || value === undefined) return '';
  return typeof value === 'string' ? value : JSON.stringify(value);
}

function escapeData(value) {
  return toCommandValue(value)
    .replace(/%/g, '%25')
    .replace(/\r/g, '%0D')
    .replace(/\n/g, '%0A');
}

function escapeProperty(value) {
  return escapeData(value)
    .replace(/:/g, '%3A')
    .replace(/,/g, '%2C');
}

function issueCommand(command, properties, message) {
  let line = `::${command}`;
  const entries = Object.entries(properties || {})
    .filter(([, value]) => value !== undefined && value !== null && value !== '');
  if (entries.length > 0) {
    line += ` ${entries.map(([key, value]) => `${key}=${escapeProperty(value)}`).join(',')}`;
  }
  line += `::${escapeData(message)}`;
  process.stdout.write(`${line}${os.EOL}`);
}

function getInput(name, options = {}) {
  const value = process.env[`INPUT_${name.replace(/ /g, '_').toUpperCase()}`] || '';
  if (options.required && !value) {
    throw new Error(`Input required and not supplied: ${name}`);
  }
  return options.trimWhitespace === false ? value : value.trim();
}

function prepareKeyValueMessage(key, value) {
  const delimiter = `ghadelimiter_${crypto.randomUUID()}`;
  const converted = toCommandValue(value);
  if (key.includes(delimiter)) {
    throw new Error('Unexpected input: output name contains delimiter');
  }
  if (converted.includes(delimiter)) {
    throw new Error('Unexpected input: output value contains delimiter');
  }
  return `${key}<<${delimiter}${os.EOL}${converted}${os.EOL}${delimiter}`;
}

function setOutput(name, value) {
  const filePath = process.env.GITHUB_OUTPUT || '';
  if (filePath) {
    if (!fs.existsSync(filePath)) {
      throw new Error('Missing file at path');
    }
    fs.appendFileSync(filePath, `${prepareKeyValueMessage(name, value)}${os.EOL}`, {
      encoding: 'utf8',
    });
    return;
  }
  process.stdout.write(os.EOL);
  issueCommand('set-output', { name }, value);
}

function setSecret(secret) {
  issueCommand('add-mask', {}, secret);
}

function info(message) {
  process.stdout.write(`${message}${os.EOL}`);
}

function warning(message, properties = {}) {
  issueCommand(
    'warning',
    properties,
    message instanceof Error ? message.toString() : message,
  );
}

function isLoopbackHostname(hostname) {
  return hostname === '127.0.0.1' || hostname === 'localhost' ||
    hostname === '::1' || hostname === '[::1]';
}

function requestIDToken(rawUrl, requestToken) {
  return new Promise((resolve, reject) => {
    let url;
    try {
      url = new URL(rawUrl);
    } catch {
      reject(new Error('Invalid OIDC request URL'));
      return;
    }
    if (url.username || url.password ||
        !['https:', 'http:'].includes(url.protocol) ||
        (url.protocol === 'http:' && !isLoopbackHostname(url.hostname))) {
      reject(new Error('Unsupported OIDC request URL'));
      return;
    }
    let settled = false;
    let timer;
    let req;
    const succeed = value => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      resolve(value);
    };
    const fail = () => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      try { req?.destroy(); } catch {}
      reject(new Error('OIDC request failed'));
    };
    const transport = url.protocol === 'https:' ? https : http;
    try {
      req = transport.request(url, {
        method: 'GET',
        agent: false,
        headers: {
          Authorization: `Bearer ${requestToken}`,
          Accept: 'application/json; api-version=2.0',
          'User-Agent': 'actions/oidc-client',
        },
      }, res => {
        if ((res.statusCode || 0) !== 200) {
          res.resume();
          fail();
          return;
        }
        const chunks = [];
        let size = 0;
        res.on('data', chunk => {
          if (settled) return;
          size += chunk.length;
          if (size > MAX_OIDC_RESPONSE) {
            fail();
            return;
          }
          chunks.push(chunk);
        });
        res.on('end', () => {
          if (settled) return;
          let body;
          try {
            body = JSON.parse(Buffer.concat(chunks).toString('utf8'));
          } catch {
            fail();
            return;
          }
          if (!body || typeof body.value !== 'string' || !body.value) {
            fail();
            return;
          }
          succeed(body.value);
        });
        res.on('aborted', fail);
        res.on('error', fail);
      });
    } catch {
      fail();
      return;
    }
    req.on('upgrade', fail);
    req.on('error', fail);
    timer = setTimeout(fail, OIDC_TIMEOUT_MS);
    try { req.end(); } catch { fail(); }
  });
}

async function getIDToken(audience) {
  const requestUrl = process.env.ACTIONS_ID_TOKEN_REQUEST_URL;
  const requestToken = process.env.ACTIONS_ID_TOKEN_REQUEST_TOKEN;
  if (!requestUrl || !requestToken) {
    throw new Error('OIDC request environment is unavailable');
  }
  const url = new URL(requestUrl);
  if (audience) url.searchParams.set('audience', audience);
  const token = await requestIDToken(url.toString(), requestToken);
  setSecret(token);
  return token;
}

module.exports = {
  getInput,
  setOutput,
  setSecret,
  info,
  warning,
  getIDToken,
};
