import { theme } from 'ant-design-vue'

const { darkAlgorithm, defaultAlgorithm } = theme

export const APP_THEME_PRIMARY = '#00776D'
export const APP_LAYOUT_BACKGROUNDS = { light: '#F1F3F9', dark: '#202020' } as const

export const APP_PRIMARY_PALETTES = {
  light: [
    '#EDF9F7',
    '#D5F2EC',
    '#ACE5D8',
    '#67CDBB',
    '#007F75',
    APP_THEME_PRIMARY,
    '#005F57',
    '#004A45',
    '#073838',
    '#062626',
  ],
  dark: [
    '#102725',
    '#143532',
    '#174643',
    '#1B5852',
    '#206861',
    APP_THEME_PRIMARY,
    '#008277',
    '#45CDB5',
    '#82E4D0',
    '#C0F3E8',
  ],
} as const

export function appLightAlgorithm(seedToken: Parameters<typeof defaultAlgorithm>[0]) {
  const token = defaultAlgorithm({
    ...seedToken,
    colorPrimary: APP_THEME_PRIMARY,
  })

  return {
    ...token,
    colorPrimary: APP_THEME_PRIMARY,
    colorPrimaryBg: APP_PRIMARY_PALETTES.light[0],
    colorPrimaryBgHover: APP_PRIMARY_PALETTES.light[1],
    colorPrimaryBorder: APP_PRIMARY_PALETTES.light[2],
    colorPrimaryBorderHover: APP_PRIMARY_PALETTES.light[3],
    colorPrimaryHover: APP_PRIMARY_PALETTES.light[4],
    colorPrimaryActive: APP_PRIMARY_PALETTES.light[6],
    colorPrimaryText: APP_THEME_PRIMARY,
    colorPrimaryTextHover: APP_PRIMARY_PALETTES.light[4],
    colorPrimaryTextActive: APP_PRIMARY_PALETTES.light[6],
    // Owner-supplied Twinkle Tray light neutrals.
    colorBgLayout: APP_LAYOUT_BACKGROUNDS.light,
    colorBgContainer: '#F9FAFD',
    colorBgElevated: '#F9FAFD',
    colorBorder: '#E5E6E9',
    colorBorderSecondary: '#E5E6E9',
    colorText: '#000000',
    colorTextSecondary: '#3E3F3F',
    colorTextTertiary: '#575B64',
    colorTextQuaternary: '#757984',
    colorFill: '#D0D2D7',
    colorFillSecondary: '#E5E6E9',
    colorFillTertiary: '#E9EBF1',
    colorFillQuaternary: '#F9FAFD',
  }
}

export function appDarkAlgorithm(
  seedToken: Parameters<typeof darkAlgorithm>[0],
  mapToken?: Parameters<typeof darkAlgorithm>[1],
) {
  const token = darkAlgorithm({
    ...seedToken,
    colorBgBase: '#141414',
    colorPrimary: APP_THEME_PRIMARY,
  }, mapToken)

  return {
    ...token,
    colorPrimary: APP_THEME_PRIMARY,
    colorPrimaryBg: APP_PRIMARY_PALETTES.dark[1],
    colorPrimaryBgHover: APP_PRIMARY_PALETTES.dark[2],
    colorPrimaryBorder: APP_PRIMARY_PALETTES.dark[3],
    colorPrimaryBorderHover: APP_PRIMARY_PALETTES.dark[4],
    colorPrimaryHover: APP_PRIMARY_PALETTES.dark[6],
    colorPrimaryActive: APP_PRIMARY_PALETTES.dark[4],
    colorPrimaryText: APP_PRIMARY_PALETTES.dark[7],
    colorPrimaryTextHover: APP_PRIMARY_PALETTES.dark[8],
    colorPrimaryTextActive: APP_PRIMARY_PALETTES.dark[7],
    // Owner-supplied Twinkle Tray dark surfaces; sidebar shares the layout.
    colorBgLayout: APP_LAYOUT_BACKGROUNDS.dark,
    colorBgContainer: '#292929',
    colorBgElevated: '#292929',
    colorBgSpotlight: '#2C2C2C',
    colorBorder: '#3B3B3B',
    colorBorderSecondary: '#303030',
    colorFill: 'rgba(255, 255, 255, 0.18)',
    colorFillSecondary: 'rgba(255, 255, 255, 0.12)',
    colorFillTertiary: 'rgba(255, 255, 255, 0.08)',
    colorFillQuaternary: 'rgba(255, 255, 255, 0.04)',
  }
}
