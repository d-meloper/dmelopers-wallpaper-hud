// Block Pet's Vue/TypeScript/UnoCSS rules, kept local to the HUD UI workspace.
// npm run lint is explicitly non-rewriting and is never part of npm run build.
import antfu from '@antfu/eslint-config'

export default antfu({
  formatters: true,
  unocss: true,
  vue: true,
  rules: {
    'antfu/if-newline': 'off',
    'style/brace-style': ['error', '1tbs'],
    'ts/no-use-before-define': 'off',
    'unused-imports/no-unused-imports': 'error',
    'vue/max-attributes-per-line': 'error',
    'vue/attributes-order': ['error', { alphabetical: true }],
    'perfectionist/sort-imports': ['error', { type: 'natural', order: 'asc' }],
  },
  ignores: ['dist/**', 'node_modules/**'],
})
