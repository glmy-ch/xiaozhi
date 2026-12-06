// gen_ranges.js —— 把「源码里用到的字符」按 TTF 的 cmap 过滤后，输出 lv_font_conv 的 -r 参数
// 依赖环境变量：
//   LVFC_DIR  lv_font_conv 的安装目录（其中含 node_modules/lv_font_conv）
//   TTF_PATH  字体文件路径
//   CP_FILE   码点列表 JSON（数组，十进制）
// 输出： stdout 打印 ranges 字符串，同时写入 CP_FILE + '.ranges'
const fs = require('fs');
const path = require('path');

const lvfc = process.env.LVFC_DIR;
const ttf = process.env.TTF_PATH;
const cpFile = process.env.CP_FILE;

if (!lvfc || !ttf || !cpFile) {
  console.error('need LVFC_DIR / TTF_PATH / CP_FILE');
  process.exit(2);
}

// opentype.js 是 lv_font_conv 的嵌套依赖
const opentype = require(path.join(lvfc, 'node_modules', 'lv_font_conv', 'node_modules', 'opentype.js'));
const font = opentype.loadSync(ttf);

const cps = JSON.parse(fs.readFileSync(cpFile, 'utf8'));
const want = [...new Set(cps)].sort((a, b) => a - b);
const have = want.filter((cp) => {
  if (cp < 0x20 || cp > 0xffff) return false;
  try {
    return font.charToGlyphIndex(String.fromCodePoint(cp)) > 0;
  } catch (e) {
    return false;
  }
});
const missing = want.filter((cp) => !have.includes(cp));

// 合并连续码点 -> 0x20-0x7e,0x4e00,0x4e01-0x4e05
const ranges = [];
let start = have[0], prev = have[0];
for (let i = 1; i < have.length; i++) {
  const cp = have[i];
  if (cp === prev + 1) { prev = cp; continue; }
  ranges.push(start === prev ? `0x${start.toString(16)}` : `0x${start.toString(16)}-0x${prev.toString(16)}`);
  start = prev = cp;
}
if (have.length) ranges.push(start === prev ? `0x${start.toString(16)}` : `0x${start.toString(16)}-0x${prev.toString(16)}`);

const spec = ranges.join(',');
fs.writeFileSync(cpFile + '.ranges', spec);
console.log(spec);
console.error(`want=${want.length} have=${have.length} missing=${missing.length}` + (missing.length ? ' missing_cp=' + missing.map(c => '0x' + c.toString(16)).join(',') : ''));
