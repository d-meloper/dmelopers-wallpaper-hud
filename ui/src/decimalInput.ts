const decimalPattern = /^[+-]?\d*(?:\.\d{0,2})?$/
const integerPattern = /^[+-]?\d*$/
const decimalFormat = new Intl.NumberFormat('en-US', { maximumFractionDigits: 2, useGrouping: false })
const decimalFormatWithTenths = new Intl.NumberFormat('en-US', {
  minimumFractionDigits: 1, maximumFractionDigits: 2, useGrouping: false,
})

export function acceptsDecimalInput(value: string, integer = false) {
  return (integer ? integerPattern : decimalPattern).test(value)
}

export function formatEditableNumber(value: number, showTenths = false) {
  return (showTenths ? decimalFormatWithTenths : decimalFormat).format(value === 0 ? 0 : value)
}

export function editableNumberStep(step: unknown, integer = false) {
  return typeof step === 'number' && Number.isFinite(step) && step > 0 && (!integer || Number.isInteger(step))
    ? step : integer ? 1 : 0.01
}
