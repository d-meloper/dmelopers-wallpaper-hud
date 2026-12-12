import { readFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { pathToFileURL } from 'node:url'

export const root = new URL('../', import.meta.url)
export const requireUi = createRequire(new URL('ui/package.json', root))
export const typescript = requireUi('typescript')

export const stubModule = source => 'data:text/javascript;base64,' + Buffer.from(source).toString('base64')
export const installedUiModule = name => pathToFileURL(requireUi.resolve(name)).href

export function testModule(source, dependencies = {}, name = 'fixture module') {
  const ts = typescript
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ES2022, target: ts.ScriptTarget.ES2022 },
  })
  const parsed = ts.createSourceFile('fixture.mjs', outputText, ts.ScriptTarget.ES2022, true, ts.ScriptKind.JS)
  const replacements = []
  const bind = literal => {
    if (!literal || !ts.isStringLiteralLike(literal))
      throw new Error(name + ': test modules must use literal import specifiers')
    const specifier = literal.text
    const url = Object.hasOwn(dependencies, specifier) && dependencies[specifier]
    if (typeof url !== 'string' || !/^(?:data:|file:|node:)/.test(url))
      throw new Error(name + ': no explicit test dependency for ' + JSON.stringify(specifier))
    replacements.push({ start: literal.getStart(parsed), end: literal.end, text: JSON.stringify(url) })
  }
  const visit = node => {
    if (ts.isImportDeclaration(node) || (ts.isExportDeclaration(node) && node.moduleSpecifier))
      bind(node.moduleSpecifier)
    else if (ts.isCallExpression(node) && node.expression.kind === ts.SyntaxKind.ImportKeyword)
      bind(node.arguments[0])
    ts.forEachChild(node, visit)
  }
  visit(parsed)
  let code = outputText
  for (const { start, end, text } of replacements.reverse())
    code = code.slice(0, start) + text + code.slice(end)
  return stubModule(code)
}

export function testFileModule(path, dependencies) {
  const url = new URL(path, root)
  return testModule(readFileSync(url, 'utf8'), dependencies, url.pathname)
}
