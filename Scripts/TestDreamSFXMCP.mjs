// Run from Node 20+ against a closed test project and a built local dream-mcp checkout.
//   node TestDreamSFXMCP.mjs --project <.uproject> --engine <UE root> --server <dream-mcp>
// This test starts one muted headless process. It never takes over a running editor.
import assert from 'node:assert/strict';
import { createHash, randomUUID } from 'node:crypto';
import { promises as fs } from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';

const { values } = parseArgs({ options: {
    project: { type: 'string' }, engine: { type: 'string' }, server: { type: 'string' }
} });
assert(values.project?.endsWith('.uproject') && values.engine && values.server,
    'Provide --project <.uproject> --engine <UE root> --server <built dream-mcp repo>.');
const uproject = await fs.realpath(values.project);
const project = path.dirname(uproject);
const engine = await fs.realpath(values.engine);
const repo = await fs.realpath(values.server);
const resolve = createRequire(path.join(repo, 'package.json')).resolve;
const load = name => import(pathToFileURL(path.join(repo, 'dist', name)).href);
const { Client } = await import(pathToFileURL(resolve('@modelcontextprotocol/client')).href);
const { InMemoryTransport } = await import(pathToFileURL(resolve('@modelcontextprotocol/server')).href);
const { DreamServer } = await load('server.js');
const { nodeLauncher } = await load('engine/process.js');
const { EndpointClient } = await load('protocol/client.js');

const id = 'zdsfxmcp' + randomUUID().slice(0, 8);
const variant = 'zdsfxmcp';
const mother = id + 'base';
const recorded = id + 'clip';
const cueId = id + 'mix';
const full = rel => path.join(project, rel);
const work = full('Saved/Experiments/DreamSFXAgent/' + id);
const source = 'DSFX/' + mother + '.dsfx';
const instance = 'DSFX/Instances/' + id + '.instance.dsfx';
const recording = 'DSFX/Waves/' + recorded + '.wav';
const graph = 'Content/DreamSFX/Graphs/MS_' + id + '.uasset';
const wave = 'Content/DreamSFX/Baked/SW_' + id + '_v' + variant + '.uasset';
const imported = 'Content/DreamSFX/Imported/SW_' + recorded + '.uasset';
const loop = 'Content/DreamSFX/Baked/SW_' + mother + '_v' + variant + '.uasset';
const cue = 'DSFX/Cues/' + cueId + '.json';
const cueAsset = 'Content/DreamSFX/Cues/DA_' + cueId + '.uasset';
const allowed = [source, instance, recording, graph, wave, imported, loop, cue, cueAsset];
const players = ['SW_' + id + '_v' + variant, 'SW_' + recorded].map(name =>
    'Content/DreamSFX/Players/MSW_' + name + '_');
const dirs = ['DSFX', 'DSFX/Instances', 'DSFX/Waves', 'DSFX/Cues', 'Content', 'Content/DreamSFX', 'Content/DreamSFX/Cues',
    'Content/DreamSFX/Graphs', 'Content/DreamSFX/Baked', 'Content/DreamSFX/Imported', 'Content/DreamSFX/Players'];
const receipt = { id, calls: [], preexisting: {}, outputs: {}, cleaned: [], failures: [] };
const stat = file => fs.lstat(file).catch(e => e.code === 'ENOENT' ? undefined : Promise.reject(e));
const hash = async file => createHash('sha256').update(await fs.readFile(file)).digest('hex');
const save = () => fs.writeFile(path.join(work, 'proof.json'), JSON.stringify(receipt, null, 2) + '\n');

async function checkDir(rel) {
    const s = await stat(full(rel));
    if (s) {
        assert(s.isDirectory() && !s.isSymbolicLink(), 'Refusing linked folder ' + rel);
        assert.equal(await fs.realpath(full(rel)), path.resolve(full(rel)), 'Unexpected folder ' + rel);
    }
    return !!s;
}

async function preflight() {
    const editors = await nodeLauncher.projectProcesses(uproject);
    assert(editors?.length === 0, 'The test requires a closed project and a working process list.');
    for (const rel of [...dirs, 'Saved', 'Saved/Experiments', 'Saved/Experiments/DreamSFXAgent',
        'Saved/DreamMCP', 'Saved/DreamMCP/artifacts', 'Saved/DreamMCP/artifacts/sfx']) {
        const exists = await checkDir(rel);
        receipt.preexisting[rel] = exists;
        if (exists) {
            const listing = await fs.readdir(full(rel));
            assert(!listing.some(name => name.toLowerCase().includes(id)), 'Test ID collision in ' + rel);
        }
    }
    for (const rel of allowed) assert.equal(await stat(full(rel)), undefined, rel);
    await fs.mkdir(path.dirname(work), { recursive: true });
    await fs.mkdir(work);
    await save();
}

// Delete only test outputs attested by an explicit "created" receipt or an exclusive fixture write.
async function remember(rel) {
    assert(allowed.includes(rel) || players.some(prefix =>
        rel.startsWith(prefix) && /^[a-f0-9]{12}\.uasset$/i.test(rel.slice(prefix.length))), 'Unexpected generated path ' + rel);
    await checkDir(path.dirname(rel));
    const file = full(rel);
    const s = await fs.lstat(file);
    assert(s.isFile() && !s.isSymbolicLink() && s.nlink === 1);
    const digest = await hash(file);
    if (receipt.outputs[rel]) assert.equal(digest, receipt.outputs[rel].digest);
    else receipt.outputs[rel] = { bytes: s.size, digest, mtime: s.mtimeMs, ino: s.ino };
    await save();
}

async function clean() {
    for (const [rel, before] of Object.entries(receipt.outputs)) {
        const file = full(rel);
        if (!await checkDir(path.dirname(rel))) continue;
        const s = await stat(file);
        if (!s?.isFile() || s.isSymbolicLink() || s.nlink !== 1 || s.ino !== before.ino ||
            s.mtimeMs !== before.mtime || await hash(file) !== before.digest) {
            receipt.failures.push('Preserved changed file ' + rel);
            continue;
        }
        await fs.unlink(file);
        receipt.cleaned.push(rel);
    }
    for (const dir of [...dirs].reverse()) {
        if (!receipt.preexisting[dir] && await checkDir(dir) && !(await fs.readdir(full(dir))).length)
            await fs.rmdir(full(dir));
    }
}

let processHandle;
const launcher = {
    ...nodeLauncher,
    spawn(command, args, options) {
        assert(!processHandle, 'Refusing a second engine launch.');
        assert.equal(args[1], '-run=DreamSFXHost');
        for (const flag of ['-AllowCommandletAudio', '-muteaudio', '-nullrhi']) assert(args.includes(flag), flag);
        assert(!args.includes('-nosound') && !args.includes('-RenderOffscreen'));
        receipt.flags = args.slice(1);
        processHandle = nodeLauncher.spawn(command, [...args, '-nop4', '-NoCrashDialog', '-NoLoadingScreen',
            '-abslog=' + path.join(work, 'host.log')], options);
        receipt.pid = processHandle.pid;
        console.log('Started DreamSFXHost', processHandle.pid);
        return processHandle;
    },
    async kill() {
        throw new Error('Forced termination disabled. The temporary host watches its parent.');
    }
};

process.env.DREAM_MCP_INLINE_AUDIO = '1';
const registry = path.join(work, 'registry');
const dream = new DreamServer({
    home: registry,
    env: { DREAM_MCP_PROJECT: uproject, DREAM_MCP_HOST_AUDIO: '1', DREAM_MCP_INLINE_AUDIO: '1' },
    launcher, log: () => {}, timings: { startMs: 180000, pluginReadyMs: 30000, stopMs: 30000 }
});
const client = new Client({ name: 'dreamsfx-test', version: '1' });

function checkResult(r) {
    assert.equal(typeof r.ok, 'boolean');
    assert(['ok', 'refused', 'source-error', 'engine-error'].includes(r.outcome));
    assert.equal(r.ok, r.outcome === 'ok');
    assert(typeof r.summary === 'string' && r.summary && !/[\r\n]/.test(r.summary));
    assert(typeof r.reason === 'string' || r.reason === null);
    if (r.outcome === 'refused') assert(r.reason);
    assert(r.data && typeof r.data === 'object' && !Array.isArray(r.data));
    for (const field of ['diagnostics', 'writes', 'artifacts', 'next']) assert(Array.isArray(r[field]), field);
    for (const a of r.artifacts) {
        assert(a.path.startsWith('Saved/DreamMCP/artifacts/sfx/') && !/[\\:]/.test(a.path) && !a.path.includes('..'));
    }
}

async function call(action, args, expected = 'ok') {
    const begin = Date.now();
    const r = await client.callTool({ name: 'dream_sfx', arguments: { action, args } }, { timeout: 60000 });
    const s = r.structuredContent;
    assert(s, 'Missing result for ' + action);
    checkResult(s);
    const entry = {
        action, args, ms: Date.now() - begin, outcome: s.outcome, reason: s.reason,
        summary: s.summary, engine: s.engine, writes: s.writes, artifacts: s.artifacts, media: r.content.map(x => x.type)
    };
    receipt.calls.push(entry);
    console.log(action, entry.ms + 'ms', entry.outcome);
    await save();
    for (const row of s.writes) {
        const rel = row.asset.startsWith('/Game/') ? 'Content/' + row.asset.slice(6).split('.')[0] + '.uasset' : row.asset;
        assert.equal(row.state, 'created', 'Unexpected overwrite by ' + action);
        await remember(rel);
    }
    assert.equal(s.outcome, expected, action + ': ' + s.summary);
    const files = s.artifacts.filter(a => a.kind === 'audio');
    const clips = r.content.filter(x => x.type === 'audio');
    assert.equal(files.length, clips.length);
    for (const [i, clip] of clips.entries()) {
        const file = full(files[i].path);
        assert.equal(await fs.realpath(file), path.resolve(file));
        const bytes = await fs.readFile(file);
        assert.equal(clip.mimeType, 'audio/wav');
        assert.equal(Buffer.compare(bytes, Buffer.from(clip.data, 'base64')), 0);
        entry.audioBytes = (entry.audioBytes ?? 0) + bytes.length;
    }
    if (action === 'profile') entry.performance = s.data;
    if (action === 'compose') entry.cue = {
        path: s.data.cuePath, status: s.data.status, layers: s.data.layers,
        macros: s.data.macros, references: s.data.references
    };
    if (action === 'bake') entry.bake = {
        status: s.data.waveStatus, pcmBytes: s.data.pcmBytes,
        trimmedFrames: s.data.bakedSignal?.trimmedFrames, overlapFrames: s.data.bakedSignal?.overlapFrames,
        boundaryStep: s.data.bakedSignal?.boundaryStep
    };
    return s;
}

async function checkTransport(ws) {
    const probe = await dream.engine.probe(ws, 'sfx');
    assert.equal(probe.state, 'alive');
    const ep = probe.endpoint;
    assert.equal(ep.pid, receipt.pid);
    assert.equal(ep.mode, 'host');
    assert.equal(ep.route, '/dream/sfx');
    assert.equal(probe.disc.protocol, 1);
    assert.equal(probe.disc.id, 'sfx');
    assert(Number.isFinite(Date.parse(probe.disc.startedAt)));
    const transport = new EndpointClient(ep, dream.engine.timings);
    const hello = await transport.hello();
    assert.equal(hello.id, 'sfx');
    assert.equal(hello.protocol, 1);
    assert.equal(hello.render, false);
    assert(!('token' in hello));
    receipt.actions = hello.actions;
    receipt.auth = {};
    for (const [name, headers, expected] of [
        ['missing', {}, 401], ['wrong', { 'X-Dream-Token': 'invalid' }, 401],
        ['origin', { 'X-Dream-Token': ep.token, Origin: 'https://example.invalid' }, 403]
    ]) {
        const response = await fetch('http://127.0.0.1:' + ep.port + ep.route + '/hello',
            { headers, signal: AbortSignal.timeout(5000), redirect: 'error' });
        receipt.auth[name] = response.status;
        assert.equal(response.status, expected);
        await response.text();
    }
    for (const [action, args, expected] of [
        ['unknown', {}, 404], ['describe', {}, 400], ['render', { id, inputs: { level: 'typo' } }, 400],
        ['verify', { id, expect: [] }, 400], ['import', { name: id }, 400]
    ]) {
        const response = await transport.request('POST', '/call', { id: 'invalid', action, args }, 3000);
        assert.equal(response.status, expected);
        checkResult(response.body);
    }

    // Enough pure Core computation to allow several real hello and cancellation requests.
    const started = await transport.call('cancel-render', 'render', {
        library: 'factory', id: 'small_magic.blastfull', backend: 'core', sampleRate: 96000,
        durationMs: 19000, compareInputs: { distance: 50 }
    });
    assert.equal(started.kind, 'job');
    const deadline = Date.now() + 10000;
    let current;
    do {
        current = await transport.job(started.job);
    } while (Date.now() < deadline && (current.state === 'queued' || (current.state === 'running' && !current.progress)));
    assert.equal(current.state, 'running', 'Long Core render finished before it could be cancelled.');
    assert(current.progress > 0 && current.progress < 1);
    const begin = Date.now();
    const busy = await transport.hello();
    const helloMs = Date.now() - begin;
    assert(busy.busy);
    const queued = await transport.call('queued', 'describe', { id: mother });
    assert.equal(queued.kind, 'job');
    assert.equal((await transport.job(queued.job)).state, 'queued');
    assert((await transport.cancel(queued.job)).cancelled);
    assert.equal((await transport.job(queued.job)).state, 'cancelled');
    const cancellation = await transport.cancel(started.job);
    assert(cancellation.cancelled);
    const final = await transport.waitJob(started.job, { deadlineMs: 30000 });
    assert.equal(final.status.state, 'cancelled');
    checkResult(final.status.result);
    assert.equal(final.status.result.reason, 'cancelled');
    assert.equal((await transport.hello()).busy, false);
    receipt.cancellation = { progress: current.progress, helloMs, state: final.status.state, queued: 'cancelled' };
    console.log('Busy hello', helloMs + 'ms', 'progress', current.progress, 'queue and worker cancelled');
    await save();
}

await preflight();
try {
    await dream.workspaces.registry.upsert({ name: id, project: uproject.replaceAll('\\', '/'),
        addedAt: new Date().toISOString(), engine: { mode: 'headless', root: engine, idleMinutes: 10 } });
    await dream.sync();
    const { workspace: ws } = await dream.workspaces.current();
    assert(ws?.engine?.editorCmdExists, 'Build the project editor before testing.');
    const active = [...ws.discovery.active].sort((a, b) => Number(b.manifest.id === 'sfx') - Number(a.manifest.id === 'sfx'));
    assert.equal(active[0]?.manifest?.id, 'sfx', 'The selected project has no enabled DreamSFX manifest.');
    receipt.plugins = active.map(p => p.manifest.id);
    const installed = active[0].manifest.actions.map(item => item.name);
    assert(installed.includes('compose') && installed.includes('import'), 'Update the plugin before testing.');
    for (const plugin of active) {
        assert(!await stat(full('Saved/DreamMCP/' + plugin.manifest.id + '.json')),
            'A discovery file already exists for ' + plugin.manifest.id);
    }
    const fixture = await fs.readFile(path.join(active[0].root, 'Resources/Presets/UI/sine-confirm-soft.dsfx'), 'utf8');
    const text = fixture.replace('sound benchmark.sine_confirm_soft', 'sound ' + mother);
    assert(text.includes('sound ' + mother));
    await fs.mkdir(full('DSFX/Waves'), { recursive: true });
    await fs.mkdir(full('DSFX/Cues'), { recursive: true });
    await fs.writeFile(full(source), text, { flag: 'wx' });
    await remember(source);

    // Prefer this plugin's commandlet in this temporary session, regardless of plugin sort order.
    const open = await dream.engine.ensureHost({ ...ws, discovery: { ...ws.discovery, active } }, 'headless', false);
    assert(open.host, open.refusal?.summary);
    assert.equal(open.host.pid, processHandle.pid);
    receipt.notReady = open.host.notReady;
    await checkTransport(ws);
    assert.deepEqual([...receipt.actions].sort(), installed.sort(), 'Every manifest action must appear in hello.');
    const [clientSide, serverSide] = InMemoryTransport.createLinkedPair();
    await dream.createMcpServer().connect(serverSide);
    await client.connect(clientSide);
    assert((await client.listTools()).tools.some(tool => tool.name === 'dream_sfx'));

    await call('find', { library: 'project', query: mother });
    await call('describe', { id: mother });
    await call('check', { id: mother });
    const rendered = await call('render', { id: mother, inputs: { transposeBy: -3 }, compareInputs: { transposeBy: 1 }, windowMs: 20 });
    await call('verify', { preset: 'confirm' });
    await call('instance', { id: mother, name: id, inputs: { transposeBy: -3 } });
    const built = await call('build', { id });
    assert.equal((await call('build', { id })).data.status, 'unchanged');
    const baked = await call('bake', { id, variant, player: true });
    assert.equal((await call('bake', { id, variant, player: true })).data.waveStatus, 'unchanged');
    const wavePath = baked.data.wavePath;
    assert(wavePath.includes(id));
    await call('wrap', { wave: wavePath, variant, lowpassHz: 2400 });
    const profile = await call('profile', { id, wave: wavePath });
    assert(profile.data.wavePlayer.pcm16Equivalent, 'PCM wave playback does not match the source.');

    const ambient = await call('bake', { id: mother, variant, trimStartMs: 8, loopCrossfadeMs: 10 });
    const metrics = ambient.data.bakedSignal;
    assert.equal(metrics.trimmedFrames, Math.round(.008 * ambient.data.render.sampleRate));
    assert.equal(metrics.overlapFrames, Math.round(.010 * ambient.data.render.sampleRate));
    assert.equal(ambient.data.pcmBytes, 4 * (ambient.data.render.frames - metrics.trimmedFrames - metrics.overlapFrames));
    assert.equal(metrics.clippedSamples, 0);
    assert(Number.isFinite(metrics.boundaryStep));

    // Reuse this run's inspected audio as a local import. No external asset or download is needed.
    const pcm = rendered.artifacts.find(a => a.kind === 'audio');
    await fs.writeFile(full(recording), await fs.readFile(full(pcm.path)), { flag: 'wx' });
    await remember(recording);
    const importArgs = { file: recording, name: recorded, player: true, lowpassHz: 6400 };
    const clip = await call('import', importArgs);
    assert.equal(clip.data.waveStatus, 'created');
    assert.equal(clip.data.frames, rendered.data.render.frames);
    assert.equal(clip.data.channels, 2);
    assert.equal((await call('import', importArgs)).data.waveStatus, 'unchanged');
    const found = await call('find', { library: 'waves', query: id });
    assert(found.data.matches.some(r => r.wave === clip.data.wavePath));
    assert(found.data.matches.some(r => r.wave === wavePath));
    await call('find', { library: 'waves', mode: 'live' }, 'refused');
    assert(built.data.assetPath.startsWith('/Game/'));
    const definition = {
        id: cueId,
        macros: { amount: .7 },
        layers: [
            {
                name: 'hit', mode: 'oneshot', trigger: 'hit', variants: [clip.data.wavePath, wavePath],
                mappings: [{ macro: 'amount', target: 'gain', min: .1, max: .8 }]
            },
            {
                name: 'detail', mode: 'oneshot', trigger: 'hit', variants: [built.data.assetPath],
                mappings: [{ macro: 'amount', target: 'input', input: 'transposeBy', min: -5, max: 5 }]
            }
        ]
    };
    await fs.writeFile(full(cue), JSON.stringify(definition, null, 2) + '\n', { flag: 'wx' });
    await remember(cue);
    const checked = await call('compose', { file: cue });
    assert.equal(checked.data.status, 'validated');
    assert.equal(checked.data.layers, 2);
    assert.equal(checked.data.references, 3);
    assert.equal(checked.data.macros, 1);
    assert.equal(checked.writes.length, 0);
    assert.equal(await stat(full(cueAsset)), undefined, 'Validation must not save a cue.');
    const saved = await call('compose', { file: cue, validateOnly: false });
    assert.equal(saved.data.status, 'created');
    assert.equal(saved.data.cuePath, '/Game/DreamSFX/Cues/DA_' + cueId + '.DA_' + cueId);
    const repeated = await call('compose', { file: cue, validateOnly: false });
    assert.equal(repeated.data.status, 'unchanged');
    await call('inspect', {}, 'refused');
    await call('capture', { op: 'status' }, 'refused');
    const actions = new Set(receipt.calls.map(c => c.action));
    assert.deepEqual(receipt.actions.filter(a => !actions.has(a)), []);
    assert.equal(Object.keys(receipt.outputs).length, 12);
} catch (e) {
    receipt.failures.push(String(e.message).slice(0, 800).replace(/[0-9a-f]{32,}/gi, '[redacted]'));
} finally {
    await client.close().catch(() => {});
    await dream.close('DreamSFX test complete').catch(() => receipt.failures.push('Host shutdown failed.'));
    receipt.exitCode = processHandle?.exitCode;
    receipt.hostExited = !!processHandle && processHandle.exitCode !== undefined && !nodeLauncher.isAlive(processHandle.pid);
    receipt.discoveryGone = !await stat(full('Saved/DreamMCP/sfx.json'));
    if (!processHandle || receipt.hostExited) await clean();
    await save();
    console.log('Receipt', path.join(work, 'proof.json'));
    console.log('Exit', receipt.exitCode, 'cleaned', receipt.cleaned.length, 'errors', receipt.failures.length);
    if (receipt.failures.length || !receipt.hostExited || !receipt.discoveryGone || receipt.exitCode !== 0)
        process.exitCode = 1;
}
