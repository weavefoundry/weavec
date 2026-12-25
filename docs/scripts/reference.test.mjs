// The reference is complete: whatever the sources let a person write or read
// has an entry on its page. (Rules are checked when the content is prepared.)
import assert from 'node:assert/strict';
import { readdir, readFile } from 'node:fs/promises';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const read = (file) => readFile(path.join(root, file), 'utf8');
const page = (name) => read(`docs/pages/reference/${name}.md`);

const matches = (text, pattern) => new Set([...text.matchAll(pattern)].map((match) => match[1]));
const undocumented = (names, text) =>
  [...names].filter((name) => !new RegExp(`${name}(?![\\w-])`).test(text)).sort();

test('every option of --help-weavec is in the options page', async () => {
  const driver = await read('lib/Frontend/Driver.cpp');
  const help = driver.match(/driverFlagsHelp\(\) \{\s*return R"\((.*?)\)"/s)[1];
  const flags = matches(help, /(?<![\w-])(--?(?:f|no-|help-)?[a-z-]*weavec[\w-]*)/g);
  assert.ok(flags.size > 20, `found only ${flags.size} options`);
  assert.deepEqual(undocumented(flags, await page('cli')), []);
});

test('every command and option of weavec is in its page', async () => {
  const text = await page('weavec');
  const commands = matches(await read('lib/Frontend/Command.cpp'), /^ {2}weavec ([a-z]+) /gm);
  assert.ok(commands.size > 5, `found only ${commands.size} commands`);
  for (const command of commands) assert.match(text, new RegExp(`^## weavec ${command}$`, 'm'));
  for (const file of ['Check', 'Fixer', 'EnforcementLedger', 'New']) {
    const helps = (await read(`lib/Frontend/${file}.cpp`)).matchAll(/R"\((.*?)\)"/gs);
    const help = [...helps].map((match) => match[1]).join('\n');
    const options = matches(help, /(?<![\w-])(--[a-z][a-z-]*)/g);
    assert.ok(options.size > 0, `found no options in ${file}.cpp`);
    assert.deepEqual(undocumented(options, text), []);
  }
});

test('every environment variable the runtime reads is in the runtime page', async () => {
  const variables = new Set();
  for (const file of await readdir(path.join(root, 'runtime')))
    if (file.endsWith('.c'))
      for (const name of matches(await read(`runtime/${file}`), /"(WEAVEC_RT_[A-Z_]+)"/g))
        variables.add(name);
  assert.ok(variables.size > 8, `found only ${variables.size} variables`);
  assert.deepEqual(undocumented(variables, await page('runtime')), []);
});

test('every kind of report is in the reports page', async () => {
  const runner = await read('scripts/run-cases.py');
  const kinds = matches(runner.match(/^KINDS = \((.*?)^\)/ms)[1], /"([a-z-]+)"/g);
  assert.ok(kinds.size > 20, `found only ${kinds.size} kinds`);
  assert.deepEqual(undocumented(kinds, await page('reports')), []);
});

test('every macro of weavec.h is in the annotations page', async () => {
  const header = await read('resources/include/weavec.h');
  const macros = matches(header, /^#define (WEAVEC_[A-Z_]*[A-Z])\b/gm);
  for (const own of ['WEAVEC_H', 'WEAVEC_H_VERSION_MAJOR', 'WEAVEC_H_VERSION_MINOR'])
    macros.delete(own);
  assert.ok(macros.size > 15, `found only ${macros.size} macros`);
  assert.deepEqual(undocumented(macros, await page('annotations')), []);
});
