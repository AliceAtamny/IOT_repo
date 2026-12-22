import {createCipheriv,createDecipheriv} from 'node:crypto'
import {check} from './policy.js'

// 12-byte IV (direction + monotonic microseconds), ciphertext, 16-byte tag.
// Keep counters across socket reconnects. The console rotates keys at boot.
export function channel(hex) {
  check(typeof hex==='string' && /^[0-9a-f]{32}$/.test(hex))
  const key=Buffer.from(hex,'hex')
  let sent=0, received=0
  return {
    encode(message) {
      const iv=Buffer.alloc(12)
      iv[0]=1
      sent=Math.max(Date.now()*1000,sent+1)
      iv.writeBigUInt64BE(BigInt(sent),4)
      const cipher=createCipheriv('aes-128-gcm',key,iv)
      const body=cipher.update(JSON.stringify(message))
      check(body.length<640)
      return Buffer.concat([iv,body,cipher.final(),cipher.getAuthTag()])
    },
    decode(frame) {
      check(frame.length>28 && frame.length<=540 && frame.readUInt32BE()===0)
      const seq=Number(frame.readBigUInt64BE(4))
      check(seq>received && Math.abs(seq/1000-Date.now())<15000)
      const decipher=createDecipheriv('aes-128-gcm',key,frame.subarray(0,12))
      decipher.setAuthTag(frame.subarray(-16))
      const data=Buffer.concat([decipher.update(frame.subarray(12,-16)),decipher.final()])
      received=seq
      return JSON.parse(data)
    }
  }
}
