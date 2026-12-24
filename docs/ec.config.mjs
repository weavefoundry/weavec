import { defineEcConfig } from '@astrojs/starlight/expressive-code';
import { dark, light } from './src/code/themes.mjs';
import { session } from './src/code/session.mjs';
import { quotedSource } from './src/code/quoted-source.mjs';
import { verdict } from './src/code/verdict.mjs';

export default defineEcConfig({
  themes: [dark, light],
  // The themes' contrast is chosen, and tested by the site's axe checks.
  minSyntaxHighlightingColorContrast: 0,
  plugins: [verdict(), quotedSource()],
  shiki: { langs: [session], langAlias: { console: 'session' } },
  // Sessions wrap: a diagnostic's end, which names its rule, has to show.
  defaultProps: {
    wrap: false,
    overridesByLang: { 'console,session': { wrap: true, hangingIndent: 4 } },
  },
  frames: { extractFileNameFromCode: false },
  styleOverrides: {
    borderRadius: '6px',
    borderColor: 'var(--rule)',
    codeFontFamily: 'var(--__sl-font-mono)',
    codeFontSize: '0.875rem',
    codeLineHeight: '1.6',
    codePaddingBlock: '0.875rem',
    codePaddingInline: '1.125rem',
    uiFontFamily: 'var(--__sl-font)',
    uiFontSize: '0.8125rem',
    // The default covers half of the line, and its comments lose their contrast.
    textMarkers: { backgroundOpacity: '20%' },
    frames: {
      shadowColor: 'transparent',
      editorActiveTabIndicatorTopColor: 'transparent',
      editorActiveTabIndicatorBottomColor: 'transparent',
      editorTabBarBorderBottomColor: 'var(--rule)',
      terminalTitlebarDotsOpacity: '0',
    },
  },
});
