#!/usr/bin/env node
'use strict';

// Stdlib reference generator for uhclang.org.
//
// Reads the stdlib's UHC sources (.uhc / .uhh) and writes one MDX page per class or
// namespace, a page per section (links + cheat sheet) and the nav file. Every
// declaration is shown twice: as written in UHC, and as the C++ the transpiler emits
// for it (what a C++ user of libuhc calls).
//
//   node index.js [config.json] [--out <dir>] [--nav <file>]
//
// What is documented: public members of `class` bodies (fields, constructors, methods,
// `object { }` statics), functions / enums / `self` fields of namespaces, and top-level
// #define / typedef / free functions that carry a `///` comment. Bodies are never shown.

const fs   = require('fs');
const path = require('path');

// ---------------------------------------------------------------------------
// UHC → C++ for declarations
// ---------------------------------------------------------------------------

const TYPE_MAP = {
  U0: 'void', U8: 'unsigned char', U16: 'unsigned short', U32: 'unsigned int',
  U64: 'unsigned long long', I8: 'char', I16: 'short', I32: 'int', I64: 'long long',
  F32: 'float', F64: 'double', F128: 'long double',
};

function mapTypes(s) {
  return s.replace(/\b(U0|U8|U16|U32|U64|I8|I16|I32|I64|F32|F64|F128)\b/g, m => TYPE_MAP[m]);
}

// Split "a, b(c, d), e<f, g>" at top-level commas.
function splitTop(s) {
  const parts = [];
  let depth = 0, cur = '';
  for (const ch of s) {
    if ('(<[{'.includes(ch)) depth++;
    else if (')>]}'.includes(ch)) depth--;
    if (ch === ',' && depth === 0) { parts.push(cur.trim()); cur = ''; continue; }
    cur += ch;
  }
  if (cur.trim()) parts.push(cur.trim());
  return parts;
}

// C++ form of one parameter: a class taken by value is `const T&` (as the transpiler
// emits it), a `lambda name(args) -> R` parameter is a callable template argument.
function cppParam(p, classes, lambdas) {
  const lm = p.match(/^lambda\s+(\w+)\s*\(([^)]*)\)\s*->\s*(.+)$/);
  if (lm) {
    const tname = `__Block_${lm[1]}`;
    lambdas.push(tname);
    return `${tname} ${lm[1]} /* (${mapTypes(lm[2])}) -> ${mapTypes(lm[3].trim())} */`;
  }
  const [decl, ...def] = p.split(/\s*=\s*/);
  const m = decl.match(/^(const\s+)?([A-Za-z_]\w*)(<.*>)?\s+([A-Za-z_]\w*)$/);
  let out = mapTypes(decl);
  if (m && classes.has(m[2])) out = `const ${m[2]}${m[3] || ''}& ${m[4]}`;
  return def.length ? `${out} = ${def.join(' = ')}` : out;
}

// C++ form of a UHC signature line (no body).
function toCpp(sig, { classes, className, isStatic }) {
  let s = sig.replace(/\b([A-Z]\w*)\.(\w+)/g, '$1::$2');
  const lambdas = [];
  const lp = s.indexOf('(');
  if (lp >= 0) {
    let depth = 0, rp = -1;
    for (let k = lp; k < s.length; k++) {
      if (s[k] === '(') depth++;
      else if (s[k] === ')' && --depth === 0) { rp = k; break; }
    }
    if (rp > lp) {
      const params = splitTop(s.slice(lp + 1, rp)).map(p => cppParam(p, classes, lambdas));
      s = mapTypes(s.slice(0, lp)) + '(' + params.join(', ') + ')' + mapTypes(s.slice(rp + 1));
    }
  } else {
    s = mapTypes(s);
  }
  if (className) {
    s = s.replace(/^constructor\b/, className).replace(/^destructor\b/, '~' + className);
  }
  if (isStatic) s = 'static ' + s;
  if (lambdas.length) {
    const tl = lambdas.map(t => `typename ${t}`).join(', ');
    s = s.startsWith('template<') ? s.replace(/^template<([^>]*)>/, `template<$1, ${tl}>`)
                                  : `template<${tl}> ${s}`;
  }
  return s.endsWith(';') ? s : s + ';';
}

// ---------------------------------------------------------------------------
// Doc comments
// ---------------------------------------------------------------------------

function parseDocs(lines) {
  const doc = { brief: '', params: new Map(), returns: null };
  const text = [];
  for (const line of lines) {
    const t = line.replace(/^\s*\/\/\/\s?/, '');
    if (t.startsWith('@param ')) {
      const rest = t.slice(7);
      const sp = rest.indexOf(' ');
      if (sp !== -1) doc.params.set(rest.slice(0, sp), rest.slice(sp + 1));
    } else if (t.startsWith('@returns ')) {
      doc.returns = t.slice(9);
    } else {
      text.push(t);
    }
  }
  doc.brief = text.filter(Boolean).join(' ');
  return doc;
}

// ---------------------------------------------------------------------------
// Source scanning
// ---------------------------------------------------------------------------

// Remove string / char literal contents and // comments (keeping /// docs) so brace
// counting is not fooled. Keeps line structure.
function maskLine(line) {
  let out = '', i = 0;
  while (i < line.length) {
    const c = line[i];
    if (c === '"' || c === "'") {
      const q = c;
      out += q; i++;
      while (i < line.length && line[i] !== q) { if (line[i] === '\\') i++; i++; out += ' '; }
      out += q; i++;
      continue;
    }
    if (c === '/' && line[i + 1] === '/') break;
    out += c; i++;
  }
  return out;
}

// Members of a block: [{ doc: [...], text: 'signature or full member', hasBody, lines }]
// lines = source lines of the block body (without the braces).
function splitMembers(lines) {
  const members = [];
  let doc = [];
  let cur = null, depth = 0, paren = 0;
  for (const raw of lines) {
    const line = raw.replace(/\r$/, '');
    const trimmed = line.trim();
    if (!cur) {
      if (trimmed.startsWith('///')) { doc.push(trimmed); continue; }
      if (trimmed === '' || trimmed.startsWith('//')) { doc = []; continue; }
      if (trimmed.startsWith('#')) { members.push({ directive: trimmed, doc: [] }); doc = []; continue; }
      cur = { doc, lines: [] };
      doc = [];
    }
    cur.lines.push(line);
    const m = maskLine(line);
    for (const ch of m) {
      if (ch === '{') depth++;
      else if (ch === '}') depth--;
      else if (ch === '(') paren++;
      else if (ch === ')') paren--;
    }
    // A member continues while braces / parens are open, or the next line starts with
    // a continuation (handled loosely: we end at depth 0 and paren 0).
    if (depth <= 0 && paren <= 0) {
      members.push(cur);
      cur = null; depth = 0; paren = 0;
    }
  }
  if (cur) members.push(cur);
  return members;
}

// Text of a member up to its body: `U8 equals(String other) { ... }` → `U8 equals(String other)`
function signatureOf(member) {
  const joined = member.lines.map(l => l.trim()).join(' ');
  const masked = maskLine(joined);
  let depth = 0;
  for (let k = 0; k < masked.length; k++) {
    if (masked[k] === '(') depth++;
    else if (masked[k] === ')') depth--;
    else if (masked[k] === '{' && depth === 0) return joined.slice(0, k).trim();
  }
  return joined.replace(/;\s*$/, '').trim();
}

// Body lines between the `{` of the member's first line and the matching `}`.
function bodyLines(member) {
  const all = member.lines;
  const first = all[0];
  const open = maskLine(first).indexOf('{');
  const inner = [first.slice(open + 1), ...all.slice(1)];
  // drop the closing brace on the last line
  const last = inner[inner.length - 1];
  const close = maskLine(last).lastIndexOf('}');
  inner[inner.length - 1] = last.slice(0, close);
  return inner;
}

function hasBlock(member, keyword) {
  return new RegExp(`^(private\\s+)?${keyword}\\s*\\{`).test(member.lines[0].trim());
}

// ---------------------------------------------------------------------------
// Parsing a source file
// ---------------------------------------------------------------------------

// Returns { types: [ { kind: 'class'|'namespace', name, doc, items } ], fileScopeItems: [...] }
// item: { kind, name, uhc, cpp, doc, group }
function parseSource(source, classes) {
  const lines = source.split('\n');
  const top = splitMembers(lines);
  const types = [];
  const fileScopeItems = [];
  let pendingTemplate = null, pendingDoc = null;

  for (const m of top) {
    if (m.directive) {
      const d = m.directive.match(/^#define\s+(\w+)(?:\s+(.*))?$/);
      if (d && m.doc) { /* docs handled below via lastDoc */ }
      continue;
    }
    const sig = signatureOf(m);
    const doc = parseDocs(m.doc);

    if (/^template\s*<[^>]*>$/.test(sig) && m.lines.length === 1) {
      pendingTemplate = sig;
      pendingDoc = doc; // `/// ...` above `template<...>` documents the declaration below
      continue;
    }
    const tpl = pendingTemplate; pendingTemplate = null;
    if (!doc.brief && pendingDoc) Object.assign(doc, pendingDoc);
    pendingDoc = null;

    const cls = sig.match(/^class\s+(\w+)\s*(<[^>]*>)?\s*(?::\s*(.+))?$/);
    if (cls) {
      const t = parseClass(cls[1], tpl || (cls[2] ? `template${cls[2].replace(/(\w+)(?=\s*[,>])/g, 'typename $1')}` : null), doc, m, classes);
      t.bases = cls[3] ? splitTop(cls[3]) : [];
      types.push(t);
      continue;
    }
    const ns = sig.match(/^namespace\s+(\w+)$/);
    if (ns) {
      const existing = types.find(t => t.kind === 'namespace' && t.name === ns[1]);
      const parsed = parseNamespace(ns[1], doc, m, classes);
      if (existing) existing.items.push(...parsed.items); else types.push(parsed);
      continue;
    }
    if (!m.doc.length) continue; // undocumented top-level code is internal
    if (/^typedef\b/.test(sig)) {
      const name = typedefName(sig);
      fileScopeItems.push({ kind: 'typedef', name, uhc: sig, cpp: toCpp(sig, { classes }), doc });
    } else if (sig.includes('(')) {
      const full = tpl ? `${tpl} ${sig}` : sig;
      fileScopeItems.push({ kind: 'function', name: fnName(sig), uhc: full, cpp: toCpp(full, { classes }), doc });
    }
  }

  // Documented #defines (a /// line right above)
  for (let i = 0; i < lines.length; i++) {
    const d = lines[i].trim().match(/^#define\s+(\w+)(?:\s+(.*))?$/);
    if (!d) continue;
    const docLines = [];
    for (let k = i - 1; k >= 0 && lines[k].trim().startsWith('///'); k--) docLines.unshift(lines[k].trim());
    const value = (d[2] || '').trim();
    const line = `#define ${d[1]}${value ? ' ' + value : ''}`;
    if (docLines.length || /^M[0-3][0-3]$/.test(d[1]))
      fileScopeItems.push({ kind: 'define', name: d[1], uhc: line, cpp: line, doc: parseDocs(docLines) });
  }
  return { types, fileScopeItems };
}

function typedefName(sig) {
  const fp = sig.match(/\(\s*\*\s*(\w+)\s*\)/);
  if (fp) return fp[1];
  const m = sig.match(/(\w+)\s*;?$/);
  return m ? m[1] : sig;
}

function fnName(sig) {
  const lp = sig.indexOf('(');
  const head = sig.slice(0, lp).trim();
  const op = head.match(/operator\s*(\S+)$/);
  if (op) return 'operator' + op[1];
  const m = head.match(/(~?\w+)$/);
  return m ? m[1] : head;
}

function parseClass(name, tpl, doc, member, classes) {
  const items = [];
  const ctx = { classes, className: name };
  let pendingTemplate = null;
  for (const m of splitMembers(bodyLines(member))) {
    if (m.directive) continue;
    const first = m.lines[0].trim();
    if (/^template\s*<.*>$/.test(first) && m.lines.length === 1) { pendingTemplate = first; continue; }
    const tpl = pendingTemplate; pendingTemplate = null;
    if (/^private\b/.test(first) || /^(init|tostring)\b/.test(first) || /^destructor\b/.test(first)) continue;
    if (hasBlock(m, 'object')) {
      for (const s of splitMembers(bodyLines(m))) {
        if (s.directive || /^private\b/.test(s.lines[0].trim())) continue;
        const sig = signatureOf(s);
        const isFn = sig.includes('(');
        items.push({
          kind: isFn ? 'static' : 'staticField', group: 'Static members',
          name: isFn ? fnName(sig) : sig.match(/(\w+)\s*(=.*)?$/)[1],
          uhc: sig, cpp: toCpp(sig, { ...ctx, isStatic: true }).replace(/^static (?!.*\()/, 'static inline '),
          doc: parseDocs(s.doc),
        });
      }
      continue;
    }
    let sig = signatureOf(m);
    if (/^constructor\b/.test(first)) {
      sig = sig.replace(/\)\s*:[^()]*\(.*$/, ')'); // initializer list is not part of the API
      items.push({ kind: 'constructor', group: 'Constructors', name: 'constructor', uhc: sig, cpp: toCpp(sig, ctx), doc: parseDocs(m.doc) });
    } else if (sig.includes('(') || /\boperator\b/.test(sig)) {
      const full = tpl ? `${tpl}\n${sig}` : sig;
      const mod = (sig.match(/^(override|open|abstract|virtual)\s+/) || [])[1];
      let cpp = toCpp(mod ? full.replace(/^((?:template<[^\n]*>\n)?)(override|open|abstract|virtual)\s+/, '$1') : full, ctx);
      if (mod === 'open' || mod === 'virtual') cpp = cpp.replace(/^((?:template<[^>]*>\s*)?)/, '$1virtual ');
      if (mod === 'abstract') cpp = cpp.replace(/^((?:template<[^>]*>\s*)?)/, '$1virtual ').replace(/;$/, ' = 0;');
      if (mod === 'override') cpp = cpp.replace(/;$/, ' override;');
      items.push({ kind: 'method', group: 'Methods', name: fnName(sig.replace(/^(override|open|abstract|virtual)\s+/, '')), uhc: full, cpp, doc: parseDocs(m.doc) });
    } else {
      const text = m.lines.map(l => l.trim()).join(' ').replace(/;\s*$/, '');
      const fieldName = (text.match(/(\w+)\s*(\[[^\]]*\])?\s*(=.*)?$/) || [])[1] || text;
      items.push({ kind: 'field', group: 'Fields', name: fieldName, uhc: text, cpp: toCpp(text, ctx), doc: parseDocs(m.doc) });
    }
  }
  return { kind: 'class', name, tpl, doc, items };
}

function parseNamespace(name, doc, member, classes) {
  const items = [];
  let pendingTemplate = null;
  for (const m of splitMembers(bodyLines(member))) {
    if (m.directive) continue;
    const first = m.lines[0].trim();
    const sig = signatureOf(m);
    if (/^template\s*<[^>]*>$/.test(sig) && m.lines.length === 1) { pendingTemplate = sig; continue; }
    const tpl = pendingTemplate; pendingTemplate = null;
    if (/^static\b/.test(first)) continue; // file-local helpers
    if (/^enum\b/.test(first)) {
      const ename = sig.match(/^enum\s+(?:class\s+)?(\w+)/)[1];
      const values = bodyLines(m).join(' ').split(',').map(v => v.trim()).filter(Boolean);
      const body = `enum ${ename} {\n${values.map(v => `    ${v},`).join('\n')}\n}`;
      items.push({ kind: 'enum', group: 'Types', name: ename, uhc: body, cpp: body + ';', doc: parseDocs(m.doc) });
    } else if (/^self\b/.test(first)) {
      for (const f of splitMembers(bodyLines(m))) {
        if (f.directive) continue;
        const fs_ = signatureOf(f);
        items.push({ kind: 'field', group: 'Fields', name: (fs_.match(/(\w+)\s*(=.*)?$/) || [])[1] || fs_, uhc: fs_, cpp: toCpp(fs_, { classes }), doc: parseDocs(f.doc) });
      }
    } else if (/^typedef\b/.test(first)) {
      items.push({ kind: 'typedef', group: 'Types', name: typedefName(sig), uhc: sig, cpp: toCpp(sig, { classes }), doc: parseDocs(m.doc) });
    } else if (sig.includes('(')) {
      const full = tpl ? `${tpl} ${sig}` : sig;
      items.push({ kind: 'function', group: 'Functions', name: fnName(sig), uhc: full, cpp: toCpp(full, { classes }), doc: parseDocs(m.doc) });
    }
  }
  return { kind: 'namespace', name, doc, items };
}

// Class names in a set of sources (a class parameter is passed as const T& in C++)
function collectClasses(sources) {
  const set = new Set();
  for (const s of sources)
    for (const m of s.matchAll(/^\s*class\s+(\w+)/gm)) set.add(m[1]);
  return set;
}

// ---------------------------------------------------------------------------
// MDX rendering
// ---------------------------------------------------------------------------

function escapeBackticks(s) {
  return s.replace(/\\/g, '\\\\').replace(/`/g, '\\`').replace(/\$\{/g, '\\${');
}

function codetabs(uhcCode, cppCode) {
  const u = escapeBackticks(uhcCode);
  const c = escapeBackticks(cppCode);
  if (!u.includes('\n') && !c.includes('\n')) return `<CodeTabs\n  uhc={\`${u}\`}\n  cpp={\`${c}\`}\n/>`;
  return `<CodeTabs\n  uhc={\`${u}\n  \`}\n  cpp={\`${c}\n  \`}\n/>`;
}

function renderParams(doc) {
  if (!doc.params.size) return '';
  return ['**Parameters**', ...[...doc.params].map(([n, d]) => `- \`${n}\` — ${d}`)].join('\n');
}

const GROUP_ORDER = ['Types', 'Fields', 'Constructors', 'Methods', 'Static members', 'Functions'];

// Anchor ids: overloads share a name, so later ones get -2, -3, ...
function assignIds(items) {
  const seen = new Map();
  for (const it of items) {
    const base = it.name.replace(/[^A-Za-z0-9_~]/g, c => ({ '=': 'eq', '+': 'plus', '-': 'minus', '*': 'mul', '/': 'div', '[': 'idx', ']': '', '<': 'lt', '>': 'gt', '!': 'not' }[c] || ''));
    const n = (seen.get(base) || 0) + 1;
    seen.set(base, n);
    it.id = n === 1 ? base : `${base}-${n}`;
  }
}

function headerLine(type) {
  if (type.kind === 'namespace') return { uhc: `namespace ${type.name}`, cpp: `namespace ${type.name}` };
  const tpl = type.tpl ? type.tpl + ' ' : '';
  const bases = type.bases && type.bases.length ? type.bases : null;
  const cppBase = b => (/^(public|protected|private)\b/.test(b) ? b : 'public ' + b).replace(/\b([a-z]\w*)\.(?=[A-Z])/g, '$1::');
  return {
    uhc: `${tpl}class ${type.name}${bases ? ' : ' + bases.join(', ') : ''}`,
    cpp: `${tpl}class ${type.name}${bases ? ' : ' + bases.map(b => mapTypes(cppBase(b))).join(', ') : ''}`,
  };
}

function renderTypePage(type) {
  assignIds(type.items);
  const h = headerLine(type);
  const parts = [`# ${type.name}`, '', type.doc.brief || '', '', codetabs(h.uhc, h.cpp), ''];
  for (const group of GROUP_ORDER) {
    const items = type.items.filter(i => i.group === group);
    if (!items.length) continue;
    parts.push(`## ${group}`, '');
    if (group === 'Fields') {
      // All fields in one block, docs as a list
      parts.push(codetabs(items.map(i => i.uhc).join('\n'), items.map(i => i.cpp).join('\n')), '');
      for (const i of items) if (i.doc.brief) parts.push(`- \`${i.name}\` — ${i.doc.brief}`);
      parts.push('');
      continue;
    }
    for (const i of items) {
      parts.push(`<H2 id="${i.id}">${i.name === 'constructor' ? type.name : i.name}</H2>`, '');
      if (i.doc.brief) parts.push(i.doc.brief, '');
      parts.push(codetabs(i.uhc, i.cpp), '');
      const p = renderParams(i.doc);
      if (p) parts.push(p, '');
      if (i.doc.returns) parts.push(`**Returns** — ${i.doc.returns}`, '');
    }
  }
  return parts.join('\n');
}

function cheatSheet(parsed, isUhc) {
  const out = [];
  for (const d of parsed.fileScopeItems) out.push(isUhc ? d.uhc : d.cpp);
  if (out.length) out.push('');
  for (const t of parsed.types) {
    const h = headerLine(t);
    out.push(`${isUhc ? h.uhc : h.cpp} {`);
    for (const group of GROUP_ORDER) {
      for (const i of t.items.filter(x => x.group === group)) {
        let line = isUhc ? i.uhc : i.cpp;
        if (group === 'Static members' && isUhc) line = `object ${line}`;
        for (const l of line.split('\n')) out.push(`    ${l}`);
      }
    }
    out.push(t.kind === 'class' && !isUhc ? '};' : '}', '');
  }
  return out.join('\n').trimEnd();
}

function renderSectionPage(section, parsed) {
  const base = section.basePath || '/stdlib';
  const byName = new Map(parsed.types.map(t => [t.name, t]));
  const links = section.namespaces.map(c => {
    const t = byName.get(c.name);
    return `- [${c.name}](${base}/${section.id}/${c.slug}) — ${t && t.doc.brief ? t.doc.brief : ''}`;
  }).join('\n');
  return [
    `# ${section.title}`, '', section.description, '', links, '',
    `<H2 id="Header">Header</H2>`, '', codetabs(section.header.uhc, section.header.cpp), '',
    `<H2 id="CheatSheet">Cheat sheet</H2>`, '', codetabs(cheatSheet(parsed, true), cheatSheet(parsed, false)), '',
  ].join('\n');
}

function renderNavFile(config, allParsed) {
  const lines = [`export const ${config.navExport} = [`,
    `  {`, `    label: "Index",`, `    slug: "",`, `    namespaces: []`, `  },`];
  config.sections.forEach((section, si) => {
    const byName = new Map(allParsed[si].types.map(t => [t.name, t]));
    lines.push(`  {`, `    label: "${section.title}",`, `    slug: "${section.id}",`, `    namespaces: [`);
    for (const c of section.namespaces) {
      const t = byName.get(c.name);
      if (!t) continue;
      assignIds(t.items);
      lines.push(`      {`, `        label: "${c.name}",`, `        slug: "${c.slug}",`, `        methods: [`);
      for (const i of t.items) {
        if (i.group === 'Fields' || /-\d+$/.test(i.id)) continue; // one entry per name
        lines.push(`          { label: "${i.name === 'constructor' ? c.name : i.name}", slug: "${i.id}" },`);
      }
      lines.push(`        ],`, `      },`);
    }
    lines.push(`    ],`, si === config.sections.length - 1 ? `  }` : `  },`);
  });
  lines.push(`]`, '');
  return lines.join('\n');
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

function main() {
  const args = process.argv.slice(2);
  const opt = name => { const k = args.indexOf(name); return k >= 0 ? args.splice(k, 2)[1] : null; };
  const outArg = opt('--out');
  const navArg = opt('--nav');
  const configPath = args[0] ? path.resolve(process.cwd(), args[0]) : path.resolve(__dirname, 'config.json');
  const config = JSON.parse(fs.readFileSync(configPath, 'utf8'));
  const outputBase = outArg ? path.resolve(outArg) : path.resolve(__dirname, config.outputBase);
  const projectRoot = path.resolve(__dirname, '..');

  const read = f => fs.readFileSync(path.resolve(projectRoot, f), 'utf8');
  const allFiles = config.sections.flatMap(s => s.sourceFiles || [s.sourceFile]);
  const classes = collectClasses(allFiles.map(read));
  const allParsed = [];
  let missing = 0;

  for (const section of config.sections) {
    const files = section.sourceFiles || [section.sourceFile];
    console.log(`\nSection "${section.id}" (${files.length} file(s))`);
    const parsed = { types: [], fileScopeItems: [] };
    for (const f of files) {
      const p = parseSource(read(f), classes);
      parsed.types.push(...p.types);
      parsed.fileScopeItems.push(...p.fileScopeItems);
    }
    allParsed.push(parsed);

    const byName = new Map(parsed.types.map(t => [t.name, t]));
    for (const c of section.namespaces) {
      const t = byName.get(c.name);
      if (!t) { console.warn(`  WARNING: "${c.name}" not found in ${files.join(', ')}`); missing++; continue; }
      const dir = path.join(outputBase, section.id, c.slug);
      fs.mkdirSync(dir, { recursive: true });
      fs.writeFileSync(path.join(dir, 'page.mdx'), renderTypePage(t), 'utf8');
      console.log(`  ${c.name}: ${t.items.length} items`);
    }
    const dir = path.join(outputBase, section.id);
    fs.mkdirSync(dir, { recursive: true });
    fs.writeFileSync(path.join(dir, 'page.mdx'), renderSectionPage(section, parsed), 'utf8');
  }

  const navFile = navArg ? path.resolve(navArg) : (config.navFile ? path.resolve(__dirname, config.navFile) : null);
  if (navFile) {
    fs.mkdirSync(path.dirname(navFile), { recursive: true });
    fs.writeFileSync(navFile, renderNavFile(config, allParsed), 'utf8');
    console.log(`\nWrote nav: ${navFile}`);
  }
  console.log(missing ? `\nDone, ${missing} missing.` : '\nDone.');
  process.exitCode = missing ? 1 : 0;
}

main();
