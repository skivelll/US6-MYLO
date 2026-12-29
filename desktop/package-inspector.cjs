'use strict';
const {createPublicKey} = require('node:crypto');
const {inspect} = require('../tools/m08_package.cjs');
const maxBytes = 6557780;
// Use the same fixed public fixture as m08_host.cjs.
const key=createPublicKey(require('node:fs').readFileSync(
  require('node:path').join(__dirname,'../build/codex/m083/vectors/test-only.pem')));
const syntheticTrust = () => new Map([['test-only',key]]);
const messages = new Map(Object.entries({
  EXTENSION:'Выберите локальный файл с расширением .mylo-fw.',
  IO_ERROR:'Не удалось прочитать файл целиком. Выберите его заново.',
  TOO_LARGE:'Пакет или образ превышает допустимый размер. Выберите меньший пакет.',
  BAD_IMAGE:'Проверьте формат манифеста и целостность образа. Возможны лишние или недостающие байты.',
  BAD_SIGNATURE:'Подпись или ключ не подтверждены. Проверьте источник пакета.',
  DOWNGRADE:'Сборка повторяется или номер выпуска не вырос. Выберите новый выпуск.',
  NOT_COMPATIBLE:'Сверьте профиль платы, версию Studio и диапазон поддерживаемых настроек.',
  UNSUPPORTED:'Эта версия API не поддерживает проверку обновления.',
  WRONG_DEVICE:'Снимок относится к другому устройству. Обновите сведения об устройстве.',
  NO_ROLLBACK:'Нет подтверждённого резервного слота. Остановите обновление.',
}));
function reject(code) {
  if (!messages.has(code)) code='BAD_IMAGE';
  return {compatible:false,package_id:null,manifest:null,installAllowed:false,
    stage:'REJECTED',errors:[{code,message:messages.get(code)}]};
}
function inspectPackage(bytes,device,studioVersion) {
  if (!(bytes instanceof Uint8Array)) return reject('BAD_IMAGE');
  if (bytes.byteLength > maxBytes) return reject('TOO_LARGE');
  try {
    const fixture = device?.mode === undefined || device.mode === 'virtual-test';
    const info = inspect(Buffer.from(bytes),fixture ? syntheticTrust() : new Map(),
      device,'synthetic-camera',studioVersion);
    return {...info,installAllowed:false,stage:'CHECKED',errors:[],scope:'SYNTHETIC'};
  } catch (error) { return reject(error.message); }
}

async function inspectFile(file,device,studioVersion,onProgress=()=>{}) {
  const progress = (stage,percent) => onProgress({stage,percent,installAllowed:false});
  function done(report) {
    progress(report.stage,report.compatible ? 100 : null);
    return report;
  }
  progress('SELECTED',0);
  if (typeof file?.name !== 'string' || !/^[^\\/\0]+\.mylo-fw$/i.test(file.name)) return done(reject('EXTENSION'));
  const size = file.size;
  if (!Number.isSafeInteger(size) || size < 12) return done(reject('BAD_IMAGE'));
  if (size > maxBytes) return done(reject('TOO_LARGE'));
  progress('READING',10);
  let data;
  try { data = await file.arrayBuffer(); } catch { return done(reject('IO_ERROR')); }
  if (!(data instanceof ArrayBuffer) || data.byteLength !== size) return done(reject('IO_ERROR'));
  progress('CHECKING',60);
  return done(inspectPackage(new Uint8Array(data),device,studioVersion));
}
module.exports = {inspectPackage,inspectFile,syntheticTrust};
