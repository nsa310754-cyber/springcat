/*
 * Bionic Runner: 拡張 HTML・JS・JSX (とても大きな数) の土台。追加機能の「拡張 HTML・JS・JSX」で使う。
 *
 * ふつうの JavaScript の数 (倍精度) は 1.8e+308 を超えると Infinity になる (1e200 * 1e200 → Infinity)。
 * 拡張では、超えたぶんを「仮数 (1 以上 10 未満) × 10 の指数乗」の形 (Big) で持ち続けるので、
 * 1e200 * 1e200 は 1e+400 になる。指数は ±9e15 まで (1e+9000000000000000)。仮数の精度は約 15 桁。
 * ふつうの範囲に収まる数は、今までどおりの number のまま (速さも変わらない)。
 *
 * しくみ: 実行する前に、ソースの計算 (+ - * / % ** < > <= >= == != === !== += ++ - typeof など) を、
 * ここの関数 (__bn.add など) の呼び出しに書き換える (TypeScript の変換器を使う。下の transformer)。
 * Math.pow・Math.floor・Math.log10 などと、JSON.parse・Number()・parseFloat() も大きな数に対応させる。
 *
 * クリッカー・放置 (idle) ゲーム向けの道具 (どれもページの中から使える):
 *   big(x)                         文字 ("1e500" など) や数を、計算できる数にする
 *   bigFormat(x, 形, 桁)           表示用の文字。形: "short" (1.23K・4.56Qa…)・"ja" (1.23万・4.56億…無量大数)・
 *                                  "sci" (1.23e+400)。桁は小数点以下の桁数 (既定 2)
 *   big.cost(基本, 倍率, 持っている数, 買う数)    買う数ぶんの合計の値段 (値段が倍率で増えていくとき)
 *   big.buyMax(お金, 基本, 倍率, 持っている数)    今のお金で、いくつまで買えるか
 *   big.log10(x)・big.cmp(a, b)・big.isBig(x)
 *   保存: JSON.stringify(データ) で文字にし、JSON.parse(文字) で戻すと、大きな数も元に戻る
 */
(function (G) {
  'use strict';
  if (G.__bn) return;

  var MAXE = 9e15;
  // 元の Math の関数 (下で大きな数に対応させる前のもの。中の計算はこちらを使う)
  var Mo = { pow: Math.pow, log10: Math.log10, floor: Math.floor, abs: Math.abs, log2: Math.log2 };
  var LN10 = Math.LN10, LOG2_10 = Mo.log2(10);

  /** 10 の k 乗 (k は整数)。正確な値の表を使う */
  var P10 = {};
  function pow10(k) {
    var v = P10[k];
    if (v === undefined) v = P10[k] = Number('1e' + k);
    return v;
  }

  /** 大きな (または、とても小さな) 数。値は m × 10^e (1 ≦ |m| < 10、e は整数) */
  function Big(m, e) {
    this.m = m;
    this.e = e;
  }
  var BP = Big.prototype;

  function isB(x) { return x instanceof Big; }

  /** (m, e) をそろえて返す。ふつうの数で表せるなら number にする */
  function make(m, e) {
    if (m === 0 || m !== m || m === Infinity || m === -Infinity) return m;
    var a = Mo.abs(m);
    if (a >= 10 || a < 1) {
      var k = Mo.floor(Mo.log10(a));
      m = m / pow10(k);
      e += k;
      a = Mo.abs(m);
      if (a >= 10) { m /= 10; e += 1; } else if (a < 1) { m *= 10; e -= 1; }
    }
    if (e > MAXE) return m > 0 ? Infinity : -Infinity;
    if (e < -MAXE) return 0;
    if (e <= 307 && e >= -307) return m * pow10(e);
    if (e === 308) {
      var v = m * 1e308;
      if (v !== Infinity && v !== -Infinity) return v;
    }
    return new Big(m, e);
  }

  /** 数を (m, e) に分ける。0・NaN・Infinity は m にそのまま入れる */
  function parts(x) {
    if (isB(x)) return x;
    if (x === 0 || x !== x || x === Infinity || x === -Infinity) return { m: x, e: 0 };
    var s = x.toExponential(), i = s.indexOf('e');
    return { m: +s.slice(0, i), e: +s.slice(i + 1) };
  }

  /** 文字を数にする。ふつうの数で表せない "1e500" などは Big にする */
  var NUMRE = /^\s*([+-]?)(\d+\.?\d*|\.\d+)(?:[eE]([+-]?\d+))?\s*$/;
  function fromString(s) {
    var n = Number(s);
    if (n !== Infinity && n !== -Infinity && (n !== 0 || !/[1-9]/.test(s.split(/[eE]/)[0]))) return n;
    var r = NUMRE.exec(s);
    if (!r) return n;
    var digits = r[2], dot = digits.indexOf('.');
    var intPart = dot < 0 ? digits : digits.slice(0, dot);
    var all = digits.replace('.', '');
    var lead = all.search(/[1-9]/);
    if (lead < 0) return r[1] === '-' ? -0 : 0;
    // 先頭の 0 でない数字からの位取り
    var e10 = intPart.length - 1 - lead;
    var m = +(all.charAt(lead) + '.' + all.slice(lead + 1, lead + 17));
    var e = e10 + (r[3] ? +r[3] : 0);
    return make(r[1] === '-' ? -m : m, e);
  }

  /** ふつうの JavaScript の「数にする」と同じ。ただし大きな数の文字は Big にする */
  function num(x) {
    var t = typeof x;
    if (t === 'number' || t === 'bigint' || isB(x)) return x;
    if (t === 'string') return fromString(x);
    if (x !== null && t === 'object') {
      var p = x.valueOf();
      if (p !== x && (typeof p !== 'object' || p === null)) return num(p);
      return num(String(x));
    }
    return +x;
  }

  /** ふつうの number に戻す (表せなければ ±Infinity か 0) */
  function toNum(x) {
    if (isB(x)) return x.e > 0 ? (x.m > 0 ? Infinity : -Infinity) : (x.m > 0 ? 0 : -0);
    return +x;
  }

  function finite(x) { return x === x && x !== Infinity && x !== -Infinity; }

  // ------------------------------------------------------------------ 計算

  function addB(a, b) {
    var pa = parts(a), pb = parts(b);
    if (!finite(pa.m) || !finite(pb.m)) return toNum(a) + toNum(b);
    if (pa.m === 0) return b;
    if (pb.m === 0) return a;
    if (pa.e < pb.e) { var t = pa; pa = pb; pb = t; var u = a; a = b; b = u; }
    var d = pa.e - pb.e;
    if (d > 17) return a;
    return make(pa.m + pb.m / pow10(d), pa.e);
  }

  function mulB(a, b) {
    var pa = parts(a), pb = parts(b);
    if (!finite(pa.m) || !finite(pb.m) || pa.m === 0 || pb.m === 0) return toNum(a) * toNum(b);
    return make(pa.m * pb.m, pa.e + pb.e);
  }

  function divB(a, b) {
    var pa = parts(a), pb = parts(b);
    if (!finite(pa.m) || !finite(pb.m) || pa.m === 0 || pb.m === 0) return toNum(a) / toNum(b);
    return make(pa.m / pb.m, pa.e - pb.e);
  }

  function powB(a, b) {
    var y = toNumExp(b);
    var pa = parts(a);
    if (!finite(pa.m) || pa.m === 0 || y !== y) return Mo.pow(toNum(a), y);
    if (y === 0) return 1;
    var neg = pa.m < 0;
    if (neg && Mo.floor(y) !== y) return NaN;
    var total = (Mo.log10(Mo.abs(pa.m)) + pa.e) * y;
    if (total !== total) return NaN;
    if (total > MAXE) return neg && y % 2 !== 0 ? -Infinity : Infinity;
    if (total < -MAXE) return 0;
    var E = Mo.floor(total);
    var M = Mo.pow(10, total - E);
    if (neg && Mo.abs(y % 2) === 1) M = -M;
    return make(M, E);
  }

  /** 指数に使う数 (大きすぎる指数は Infinity) */
  function toNumExp(b) { return isB(b) ? toNum(b) : +b; }

  function cmpB(a, b) {
    // a < b → -1、a = b → 0、a > b → 1、比べられない (NaN) → NaN
    var pa = parts(a), pb = parts(b);
    if (pa.m !== pa.m || pb.m !== pb.m) return NaN;
    if (!finite(pa.m) || !finite(pb.m)) {
      var x = toNum(a), y = toNum(b);
      return x < y ? -1 : x > y ? 1 : 0;
    }
    var sa = pa.m > 0 ? 1 : pa.m < 0 ? -1 : 0, sb = pb.m > 0 ? 1 : pb.m < 0 ? -1 : 0;
    if (sa !== sb) return sa < sb ? -1 : 1;
    if (sa === 0) return 0;
    var r;
    if (pa.e !== pb.e) r = pa.e < pb.e ? -1 : 1;
    else r = pa.m === pb.m ? 0 : (Mo.abs(pa.m) < Mo.abs(pb.m) ? -1 : 1);
    return sa > 0 ? r : -r;
  }

  function hasBig(a, b) { return isB(a) || isB(b); }
  function nb(a, b) { return typeof a === 'bigint' || typeof b === 'bigint'; }

  var bn = {
    Big: Big,
    add: function (a, b) {
      if (typeof a === 'number' && typeof b === 'number') {
        var r = a + b;
        if (finite(r) || !finite(a) || !finite(b)) return r;
        return addB(a, b);
      }
      if (!hasBig(a, b)) return a + b;
      if (typeof a === 'string' || typeof b === 'string') return String(a) + String(b);
      a = num(a); b = num(b);
      if (nb(a, b)) return a + b;
      return addB(a, b);
    },
    sub: function (a, b) {
      if (typeof a === 'number' && typeof b === 'number') {
        var r = a - b;
        if (finite(r) || !finite(a) || !finite(b)) return r;
      } else {
        a = num(a); b = num(b);
        if (nb(a, b)) return a - b;
      }
      return addB(a, bn.neg(b));
    },
    mul: function (a, b) {
      if (typeof a === 'number' && typeof b === 'number') {
        var r = a * b;
        if ((finite(r) && (r !== 0 || a === 0 || b === 0)) || !finite(a) || !finite(b)) return r;
      } else {
        a = num(a); b = num(b);
        if (nb(a, b)) return a * b;
      }
      return mulB(a, b);
    },
    div: function (a, b) {
      if (typeof a === 'number' && typeof b === 'number') {
        var r = a / b;
        if ((finite(r) && (r !== 0 || a === 0)) || !finite(a) || !finite(b) || b === 0) return r;
      } else {
        a = num(a); b = num(b);
        if (nb(a, b)) return a / b;
      }
      return divB(a, b);
    },
    mod: function (a, b) {
      if (!hasBig(a, b)) {
        if (typeof a === 'number' && typeof b === 'number') return a % b;
        a = num(a); b = num(b);
        if (nb(a, b) || !hasBig(a, b)) return a % b;
      }
      a = num(a); b = num(b);
      if (cmpB(bn.abs(a), bn.abs(b)) < 0) return a;
      // 大きすぎて余りは求められない (仮数の精度が足りない)。0 とみなす
      return 0;
    },
    pow: function (a, b) {
      if (typeof a === 'number' && typeof b === 'number') {
        var r = Mo.pow(a, b);
        if ((finite(r) && (r !== 0 || a === 0 || b === -Infinity)) || !finite(a) || !finite(b) || r !== r) return r;
      } else {
        a = num(a); b = num(b);
        if (nb(a, b)) return a ** b;
      }
      return powB(a, b);
    },
    neg: function (x) {
      if (typeof x === 'number') return -x;
      if (isB(x)) return new Big(-x.m, x.e);
      x = num(x);
      return isB(x) ? new Big(-x.m, x.e) : -x;
    },
    pos: function (x) {
      if (typeof x === 'number' || isB(x)) return x;
      x = num(x);
      if (typeof x === 'bigint') return +x; // ふつうと同じく TypeError
      return x;
    },
    abs: function (x) {
      x = num(x);
      return isB(x) ? new Big(Mo.abs(x.m), x.e) : Mo.abs(x);
    },
    lt: function (a, b) {
      if (!hasBig(a, b)) return a < b;
      return cmpB(num(a), num(b)) === -1;
    },
    gt: function (a, b) {
      if (!hasBig(a, b)) return a > b;
      return cmpB(num(a), num(b)) === 1;
    },
    le: function (a, b) {
      if (!hasBig(a, b)) return a <= b;
      var r = cmpB(num(a), num(b));
      return r === -1 || r === 0;
    },
    ge: function (a, b) {
      if (!hasBig(a, b)) return a >= b;
      var r = cmpB(num(a), num(b));
      return r === 1 || r === 0;
    },
    eq: function (a, b) {
      if (!hasBig(a, b)) return a == b; // eslint-disable-line eqeqeq
      if (a === null || b === null || a === undefined || b === undefined) return false;
      return cmpB(num(a), num(b)) === 0;
    },
    ne: function (a, b) { return !bn.eq(a, b); },
    seq: function (a, b) {
      if (!hasBig(a, b)) return a === b;
      return isB(a) && isB(b) && a.m === b.m && a.e === b.e;
    },
    sne: function (a, b) { return !bn.seq(a, b); },
    typeof: function (x) { return isB(x) ? 'number' : typeof x; },
    /** ++ / -- */
    inc: function (x) { return bn.add(num(x), 1); },
    dec: function (x) { return bn.sub(num(x), 1); },
    /** x++ の値 (増やす前の値を、数にして返す) */
    post: function (old) { return num(old); },
    /** o[k] 演算= v */
    cset: function (o, k, op, v) { return (o[k] = bn[op](o[k], v)); },
    /** o[k]++ など。d は +1 か -1 */
    cinc: function (o, k, d, post) {
      var old = num(o[k]);
      o[k] = bn.add(old, d);
      return post ? old : o[k];
    },
    /** 書かれた数 (1e400 など、ふつうでは表せないもの) */
    lit: function (text) { return fromString(String(text).replace(/_/g, '')); },
    Number: function (x) {
      if (arguments.length === 0) return 0;
      if (isB(x)) return x;
      var v = Number(x);
      if (finite(v) && (v !== 0 || typeof x !== 'string')) return v;
      return typeof x === 'string' ? fromString(x) : v;
    },
    parseFloat: function (x) {
      var v = parseFloat(x);
      if (v !== Infinity && v !== -Infinity && v !== 0) return v;
      if (isB(x)) return x;
      var r = /^\s*[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?/.exec(String(x));
      return r ? fromString(r[0]) : v;
    },
    num: num,
    cmp: function (a, b) { return cmpB(num(a), num(b)); },
    isBig: isB,
    log10: function (x) {
      x = num(x);
      if (isB(x)) return x.m > 0 ? Mo.log10(x.m) + x.e : NaN;
      return Mo.log10(x);
    }
  };

  // ------------------------------------------------------------- 表示・変換

  /** 仮数を 15 桁に丸めた (m, e)。表示に使う */
  function rounded(x, digits) {
    var m = +x.m.toPrecision(digits), e = x.e;
    if (Mo.abs(m) >= 10) { m /= 10; e += 1; }
    return { m: m, e: e };
  }

  function expText(e) { return (e < 0 ? 'e-' : 'e+') + Mo.abs(e); }

  BP.toString = function (radix) {
    if (radix !== undefined && radix !== 10) return toNum(this).toString(radix);
    var r = rounded(this, 15);
    return String(r.m) + expText(r.e);
  };
  BP.toLocaleString = function () { return this.toString(); };
  BP.valueOf = function () { return toNum(this); };
  BP.toJSON = function () { return this.toString(); };
  // ふつうの数と同じく、とても大きい数の toFixed は指数の形になる
  BP.toFixed = function () { return this.toString(); };
  BP.toExponential = function (d) {
    if (d === undefined) return this.toString();
    var r = rounded(this, d + 1);
    return r.m.toFixed(d) + expText(r.e);
  };
  BP.toPrecision = function (p) {
    if (p === undefined) return this.toString();
    var r = rounded(this, p);
    return r.m.toFixed(Math.max(0, p - 1)) + expText(r.e);
  };
  BP[Symbol.toPrimitive] = function (hint) { return hint === 'number' ? toNum(this) : this.toString(); };

  var SHORT = ['', 'K', 'M', 'B', 'T', 'Qa', 'Qi', 'Sx', 'Sp', 'Oc', 'No', 'Dc', 'UDc', 'DDc', 'TDc', 'QaDc',
    'QiDc', 'SxDc', 'SpDc', 'OcDc', 'NoDc', 'Vg'];
  var JA = [[68, '無量大数'], [64, '不可思議'], [60, '那由他'], [56, '阿僧祇'], [52, '恒河沙'], [48, '極'],
    [44, '載'], [40, '正'], [36, '澗'], [32, '溝'], [28, '穣'], [24, '𥝱'], [20, '垓'], [16, '京'], [12, '兆'],
    [8, '億'], [4, '万']];

  function trimZeros(s) { return s.indexOf('.') < 0 ? s : s.replace(/\.?0+$/, ''); }

  /** 表示用の文字にする。形は "short" (既定)・"ja"・"sci" */
  function bigFormat(x, style, digits) {
    x = num(x);
    if (typeof x === 'bigint') x = fromString(x.toString());
    digits = digits === undefined ? 2 : Math.max(0, Math.min(15, digits | 0));
    if (x !== x) return 'NaN';
    if (x === Infinity) return '∞';
    if (x === -Infinity) return '-∞';
    var p = parts(x);
    if (p.m === 0) return '0';
    if (p.m < 0) return '-' + bigFormat(bn.neg(x), style, digits);
    var r = rounded(p, 15), e = r.e;
    if (e < 3 && !isB(x)) return trimZeros(x.toFixed(digits));
    if (style === 'sci') return trimZeros(r.m.toFixed(digits)) + expText(e);
    if (style === 'ja') {
      for (var i = 0; i < JA.length; i++) {
        var u = JA[i][0];
        if (e >= u && e < u + 4) {
          return trimZeros((r.m * pow10(e - u)).toFixed(digits)) + JA[i][1];
        }
      }
      if (e < 4) return trimZeros((r.m * pow10(e)).toFixed(digits));
      return trimZeros(r.m.toFixed(digits)) + expText(e);
    }
    var g = Mo.floor(e / 3);
    if (g < SHORT.length) return trimZeros((r.m * pow10(e - g * 3)).toFixed(digits)) + SHORT[g];
    return trimZeros(r.m.toFixed(digits)) + expText(e);
  }

  /** 文字や数を、計算できる数にする */
  function big(x) { return num(x); }
  big.format = bigFormat;
  big.log10 = bn.log10;
  big.cmp = bn.cmp;
  big.isBig = isB;
  /** 値段が 基本 × 倍率^持っている数 で増えていくとき、count 個 買う合計 */
  big.cost = function (base, rate, owned, count) {
    count = count === undefined ? 1 : count;
    var first = bn.mul(base, bn.pow(rate, owned));
    if (bn.eq(rate, 1)) return bn.mul(first, count);
    return bn.div(bn.mul(first, bn.sub(bn.pow(rate, count), 1)), bn.sub(rate, 1));
  };
  /** 今のお金で、いくつまで買えるか (big.cost と同じ値段の決まり) */
  big.buyMax = function (money, base, rate, owned) {
    var first = bn.mul(base, bn.pow(rate, owned));
    if (bn.lt(money, first)) return 0;
    if (bn.eq(rate, 1)) return Mo.floor(toNum(bn.div(money, first)));
    // n = floor(log_rate(money × (rate - 1) / first + 1))
    var x = bn.add(bn.div(bn.mul(money, bn.sub(rate, 1)), first), 1);
    var n = Mo.floor(bn.log10(x) / bn.log10(rate) + 1e-9);
    // 丸めの誤差で 1 つ多く数えていたら減らす
    while (n > 0 && bn.gt(big.cost(base, rate, owned, n), money)) n--;
    return n;
  };

  // ---------------------------------------------------- Math などを大きな数に対応させる

  var M = Math, orig = {};
  ['floor', 'ceil', 'round', 'trunc', 'abs', 'sign', 'sqrt', 'cbrt', 'log10', 'log', 'log2', 'exp', 'pow',
    'max', 'min'].forEach(function (k) { orig[k] = M[k]; });

  function round1(k) {
    return function (x) {
      if (!isB(x)) return orig[k](x);
      if (x.e >= 0) return x; // 大きな数はもう整数
      // とても小さな数 (|x| < 1)
      if (k === 'floor') return x.m > 0 ? 0 : -1;
      if (k === 'ceil') return x.m > 0 ? 1 : -0;
      return x.m > 0 ? 0 : -0;
    };
  }
  M.floor = round1('floor');
  M.ceil = round1('ceil');
  M.round = round1('round');
  M.trunc = round1('trunc');
  M.abs = function (x) { return isB(x) ? bn.abs(x) : orig.abs(x); };
  M.sign = function (x) { return isB(x) ? orig.sign(x.m) : orig.sign(x); };
  M.sqrt = function (x) { return isB(x) ? (x.m < 0 ? NaN : powB(x, 0.5)) : orig.sqrt(x); };
  M.cbrt = function (x) {
    if (!isB(x)) return orig.cbrt(x);
    var r = powB(bn.abs(x), 1 / 3);
    return x.m < 0 ? bn.neg(r) : r;
  };
  M.log10 = function (x) { return isB(x) ? bn.log10(x) : orig.log10(x); };
  M.log = function (x) { return isB(x) ? bn.log10(x) * LN10 : orig.log(x); };
  M.log2 = function (x) { return isB(x) ? bn.log10(x) * LOG2_10 : orig.log2(x); };
  M.exp = function (x) {
    if (!isB(x)) {
      var r = orig.exp(x);
      if (finite(r) && (r !== 0 || !finite(x))) return r;
      if (x !== x) return r;
    }
    return powB(Math.E, x);
  };
  M.pow = function (a, b) { return bn.pow(a, b); };
  function pick(dir) {
    return function () {
      var best = dir > 0 ? -Infinity : Infinity;
      for (var i = 0; i < arguments.length; i++) {
        var v = num(arguments[i]);
        if (v !== v) return NaN;
        if (cmpB(v, best) === dir) best = v;
      }
      return best;
    };
  }
  M.max = pick(1);
  M.min = pick(-1);

  var gIsFinite = G.isFinite, gIsNaN = G.isNaN, nIsFinite = Number.isFinite, nIsNaN = Number.isNaN,
    nIsInteger = Number.isInteger;
  G.isFinite = function (x) { return isB(x) || gIsFinite(x); };
  G.isNaN = function (x) { return !isB(x) && gIsNaN(x); };
  Number.isFinite = function (x) { return isB(x) || nIsFinite(x); };
  Number.isNaN = function (x) { return !isB(x) && nIsNaN(x); };
  Number.isInteger = function (x) { return isB(x) ? x.e >= 0 : nIsInteger(x); };

  // 保存した大きな数 ("1e+400" の形の文字) を、JSON.parse で数に戻す
  var BIGTEXT = /^[-+]?(\d+(\.\d*)?|\.\d+)[eE][+-]?\d+$/;
  var realParse = JSON.parse;
  JSON.parse = function (text, reviver) {
    return realParse(text, function (k, v) {
      if (typeof v === 'string' && v.length < 40 && BIGTEXT.test(v)) {
        var n = fromString(v);
        if (isB(n)) v = n;
      }
      return reviver ? reviver.call(this, k, v) : v;
    });
  };

  // ------------------------------------------------------------- ソースの書き換え

  /**
   * TypeScript の変換器 (ts) で使う、計算を __bn の呼び出しに書き換える変換。
   * ts.transpileModule(…, { transformers: { before: [__bn.transformer(ts)] } }) のように使う
   */
  bn.transformer = function (ts) {
    var K = ts.SyntaxKind;
    var BIN = {}, ASG = {};
    BIN[K.PlusToken] = 'add'; BIN[K.MinusToken] = 'sub'; BIN[K.AsteriskToken] = 'mul';
    BIN[K.SlashToken] = 'div'; BIN[K.PercentToken] = 'mod'; BIN[K.AsteriskAsteriskToken] = 'pow';
    BIN[K.LessThanToken] = 'lt'; BIN[K.GreaterThanToken] = 'gt'; BIN[K.LessThanEqualsToken] = 'le';
    BIN[K.GreaterThanEqualsToken] = 'ge'; BIN[K.EqualsEqualsToken] = 'eq'; BIN[K.ExclamationEqualsToken] = 'ne';
    BIN[K.EqualsEqualsEqualsToken] = 'seq'; BIN[K.ExclamationEqualsEqualsToken] = 'sne';
    ASG[K.PlusEqualsToken] = 'add'; ASG[K.MinusEqualsToken] = 'sub'; ASG[K.AsteriskEqualsToken] = 'mul';
    ASG[K.SlashEqualsToken] = 'div'; ASG[K.PercentEqualsToken] = 'mod'; ASG[K.AsteriskAsteriskEqualsToken] = 'pow';
    return function (ctx) {
      var f = ctx.factory;
      function call(name, args) {
        return f.createCallExpression(f.createPropertyAccessExpression(f.createIdentifier('__bn'), name),
          undefined, args);
      }
      /** 同じ場所をもう一度読むための写し (名前か this だけ) */
      function again(n) {
        if (ts.isIdentifier(n)) return f.createIdentifier(n.text);
        if (n.kind === K.ThisKeyword) return f.createThis();
        return null;
      }
      /** a.b / a[b] を (入れ物, 名前) に分ける。書き換えられない形なら null */
      function target(n) {
        if (ts.isPropertyAccessExpression(n) && !ts.isPrivateIdentifier(n.name) && !n.questionDotToken) {
          return [n.expression, f.createStringLiteral(n.name.text)];
        }
        if (ts.isElementAccessExpression(n) && !n.questionDotToken) return [n.expression, n.argumentExpression];
        return null;
      }
      function assign(left, op, right, original) {
        var id = again(left);
        if (id) return f.createAssignment(left, call(op, [id, right]));
        var t = target(left);
        if (t) return call('cset', [t[0], t[1], f.createStringLiteral(op), right]);
        // this.#x など: 入れ物が this なら読み直せる
        if (ts.isPropertyAccessExpression(left) && left.expression.kind === K.ThisKeyword) {
          return f.createAssignment(left, call(op, [f.createPropertyAccessExpression(f.createThis(), left.name), right]));
        }
        return original;
      }
      function step(operand, inc, post, original) {
        var id = again(operand);
        if (id && ts.isIdentifier(operand)) {
          var set = f.createAssignment(operand, call(inc ? 'inc' : 'dec', [id]));
          return post ? call('post', [f.createIdentifier(operand.text), set]) : f.createParenthesizedExpression(set);
        }
        var t = target(operand);
        if (t) {
          return call('cinc', [t[0], t[1], inc ? f.createNumericLiteral(1) : f.createPrefixUnaryExpression(K.MinusToken,
            f.createNumericLiteral(1)), post ? f.createTrue() : f.createFalse()]);
        }
        return original;
      }
      function visit(node) {
        // 型の部分 (TypeScript) は書き換えない
        if (ts.isTypeNode && ts.isTypeNode(node)) return node;
        var n = ts.visitEachChild(node, visit, ctx);
        if (ts.isBinaryExpression(n)) {
          var k = n.operatorToken.kind;
          if (BIN[k]) return call(BIN[k], [n.left, n.right]);
          if (ASG[k]) return assign(n.left, ASG[k], n.right, n);
        } else if (ts.isPrefixUnaryExpression(n)) {
          if (n.operator === K.MinusToken) {
            if (ts.isNumericLiteral(n.operand) && n.operand.text !== 'Infinity') return n;
            return call('neg', [n.operand]);
          }
          if (n.operator === K.PlusToken) return call('pos', [n.operand]);
          if (n.operator === K.PlusPlusToken) return step(n.operand, true, false, n);
          if (n.operator === K.MinusMinusToken) return step(n.operand, false, false, n);
        } else if (ts.isPostfixUnaryExpression(n)) {
          if (n.operator === K.PlusPlusToken) return step(n.operand, true, true, n);
          if (n.operator === K.MinusMinusToken) return step(n.operand, false, true, n);
        } else if (ts.isNumericLiteral(n)) {
          // n.text は「+ 書かれた文字」に直したもの (1e400 は "Infinity") なので、元のソースの文字を読む
          var text = (n.pos >= 0 && src ? src.slice(ts.skipTrivia(src, n.pos), n.end) : n.text).replace(/_/g, '');
          if (!/^0[xXoObB]/.test(text)) {
            var v = Number(text);
            if (!finite(v) || (v === 0 && /[1-9]/.test(text.split(/[eE]/)[0]))) {
              return call('lit', [f.createStringLiteral(text)]);
            }
          }
        } else if (ts.isTypeOfExpression(n)) {
          // 宣言されていない名前の typeof でも止まらないように、先にふつうの typeof で確かめる
          if (ts.isIdentifier(n.expression)) {
            return f.createConditionalExpression(
              f.createStrictEquality(f.createTypeOfExpression(f.createIdentifier(n.expression.text)),
                f.createStringLiteral('undefined')),
              undefined, f.createStringLiteral('undefined'), undefined,
              call('typeof', [f.createIdentifier(n.expression.text)]));
          }
          return call('typeof', [n.expression]);
        } else if (ts.isCallExpression(n) && ts.isIdentifier(n.expression)
            && (n.expression.text === 'Number' || n.expression.text === 'parseFloat')) {
          return call(n.expression.text, n.arguments);
        }
        return n;
      }
      var src = null;
      return function (sf) { src = sf.text; return ts.visitNode(sf, visit); };
    };
  };

  G.__bn = bn;
  G.big = big;
  G.bigFormat = bigFormat;
})(typeof window !== 'undefined' ? window : globalThis);
