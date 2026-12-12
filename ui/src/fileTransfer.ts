const bytesPerChunk = 128 * 1024

function base64(bytes: Uint8Array) {
  let binary = ''
  for (let offset = 0; offset < bytes.byteLength; offset += 8192) {
    binary += String.fromCharCode(...bytes.subarray(offset, offset + 8192))
  }
  return btoa(binary)
}

export async function* fileChunks(file: File) {
  for (let offset = 0; offset < file.size; offset += bytesPerChunk) {
    const bytes = new Uint8Array(await file.slice(offset, offset + bytesPerChunk).arrayBuffer())
    yield { offset, data: base64(bytes) }
  }
}

export function hasDroppedFiles(event: DragEvent) {
  return !!event.dataTransfer && (event.dataTransfer.types.includes('Files') || event.dataTransfer.files.length > 0)
}
