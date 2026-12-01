/** Send a streamed request with distinct target and proxy credentials. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { Agent, request } from 'node:http';
import { createConnection } from 'node:net';

const [mode, proxyPort, targetPort, nativePolicy] = process.argv.slice(2);
const scheme = ['https', 'untrusted'].includes(mode) ? 'https' : 'http';
const agentOptions = {
  proxyEnv: {
    http_proxy: scheme + '://fixture:proxy%40secret@127.0.0.1:' + proxyPort,
    HTTP_PROXY: 'http://127.0.0.1:1',
    no_proxy: mode === 'bypass' ? '127.0.0.1:' + targetPort : 'elsewhere.test',
    NO_PROXY: '*'
  }
};
const agent = new Agent(agentOptions);
try {
  const requestUrl = 'http://127.0.0.1:' + targetPort + '/a%2fb?next=%2F';
  if (nativePolicy && mode === 'http') {
    const wrongTarget = request(requestUrl, {
      agent,
      path: 'http://user:fixture-secret@different.test/path'
    });
    const closed = once(wrongTarget, 'close');

    assert.throws(() => wrongTarget.flushHeaders(), {
      code: 'ERR_INVALID_ARG_VALUE'
    });

    wrongTarget.destroy();
    await closed;

    class DirectAgent extends Agent {
      createConnection() {
        return createConnection({ host: '127.0.0.1', port: Number(targetPort) });
      }
    }

    const direct = new DirectAgent(agentOptions);
    try {
      const wrongSocket = request(requestUrl, { agent: direct });
      const reply = once(wrongSocket, 'response');
      wrongSocket.end();
      await assert.rejects(reply, { code: 'ERR_MITE_UNSUPPORTED_API' });
    } finally {
      direct.destroy();
    }
  }

  const client = request(requestUrl, {
    agent,
    method: 'PUT',
    headers: { Authorization: 'Bearer origin-only' }
  });
  const result = once(client, 'response');
  client.write('first');
  client.end('second');
  if (mode === 'untrusted') {
    await assert.rejects(result, (error) =>
      ['UNABLE_TO_VERIFY_LEAF_SIGNATURE', 'UNABLE_TO_GET_ISSUER_CERT_LOCALLY'].includes(error.code)
    );
  } else {
    const [response] = await result;
    assert.equal(response.statusCode, 201);
    let body = '';
    for await (const chunk of response) {
      body += chunk;
    }
    assert.equal(body, 'firstsecond');
  }
  console.log('verified ' + mode);
} finally {
  agent.destroy();
}
