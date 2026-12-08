/**
 * 本地相对图片解析。
 *
 * Jmark 里插入的图片会转成 data: URL 内嵌进 Markdown，但打开别人写的文档时，
 * 常见写法是相对路径（如 `![打赏](Donate.jpg)`）。WebView2 页面用的是内嵌资源地址，
 * 相对路径会相对于页面而不是 Markdown 所在目录解析，于是图片加载失败。
 *
 * 这里把相对路径按当前文档目录解析成真实磁盘路径，通过原生桥 read_image 读成
 * data: URL。注意两点：
 *   1. 不修改 Markdown 源码（源码是唯一真值，改了会污染用户的文档）；
 *   2. 即时渲染 / 所见即所得模式的图片位于 contenteditable 里，Lute 会读取 img 的
 *      src 属性反向生成 Markdown。因此这里不碰 DOM 属性，而是用 CSS 的
 *      `content: url(...)` 覆盖显示 —— src 保持原样，编辑内容不会被改写。
 *
 * 分屏预览则通过 Vditor 的 preview.transform 回调直接把 HTML 里的图片地址换掉。
 */
(function () {
    'use strict';

    var STYLE_ID = 'jmark-local-images-style';
    var MAX_ENTRIES = 60;          // 缓存上限，避免大图占满内存
    var MAX_WORKERS = 4;           // read_image 并发数

    var docPath = '';
    var generation = 0;            // 换文档时作废旧文档尚未返回的异步读取结果
    var cache = new Map();         // key(小写绝对路径) → { dataUrl, variants:Set }
    var missing = new Set();       // 读取失败的路径，避免每次输入都重试

    // -------------------------------------------------------------------
    // 路径工具
    // -------------------------------------------------------------------
    function decodePath(s) {
        try { return decodeURIComponent(s); } catch (e) { return s; }
    }

    function normalize(raw) {
        var s = String(raw == null ? '' : raw);
        if (s.charAt(0) === '<' && s.charAt(s.length - 1) === '>') s = s.slice(1, -1);
        s = s.replace(/&amp;/g, '&').trim();
        var cut = s.search(/[?#]/);
        if (cut >= 0) s = s.slice(0, cut);
        return decodePath(s).replace(/\\/g, '/');
    }

    function isRelative(s) {
        if (!s) return false;
        // 协议 URL（http:, data:, C: 等）、协议相对 URL、锚点都不处理
        if (/^[a-z][a-z0-9+.-]*:/i.test(s) || s.indexOf('//') === 0 || s.charAt(0) === '#') return false;
        return true;
    }

    /** 相对路径 → Windows 绝对路径（保留盘符，分隔符统一为反斜杠） */
    function resolvePath(raw, base) {
        var rel = normalize(raw);
        if (!isRelative(rel)) return null;

        var basePath = String(base || '').replace(/\\/g, '/');
        if (!basePath) return null;                 // 未保存到文件的文档无从解析
        // `/images/a.png` 视为文档所在盘符的根目录路径
        if (rel.charAt(0) === '/') {
            var drive = /^([a-z]:)/i.exec(basePath);
            return drive ? drive[1] + '\\' + rel.slice(1).replace(/\//g, '\\') : null;
        }
        var slash = basePath.lastIndexOf('/');
        var dir = slash >= 0 ? basePath.slice(0, slash) : '';
        if (!dir && /^[a-z]:/i.test(basePath)) dir = basePath.slice(0, 2);

        var parts = dir ? dir.split('/') : [];
        rel.split('/').forEach(function (seg) {
            if (!seg || seg === '.') return;
            if (seg === '..') { parts.pop(); return; }
            parts.push(seg);
        });
        if (!parts.length) return null;
        return parts.join('\\');
    }

    // -------------------------------------------------------------------
    // 从 Markdown 中收集图片引用
    // -------------------------------------------------------------------
    function collect(markdown) {
        // 代码块里的 `![...](...)` 只是示例文本，不该当成要读取的图片
        var text = String(markdown || '')
            .replace(/```[\s\S]*?```/g, '')
            .replace(/~~~[\s\S]*?~~~/g, '');
        var found = [];

        // ![alt](path) / ![alt](path "title") / ![alt](<path with space>)
        var inline = /!\[[^\]]*\]\(\s*(<[^>\n]+>|[^\s)]+)(?:\s+["'][^\n]*?["'])?\s*\)/g;
        var m;
        while ((m = inline.exec(text)) !== null) found.push(m[1]);

        // HTML <img src="...">
        var html = /<img\b[^>]*\bsrc\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+))/gi;
        while ((m = html.exec(text)) !== null) found.push(m[1] || m[2] || m[3]);

        // 引用式图片 ![alt][id] + [id]: path
        var defs = Object.create(null);
        var defRe = /^\s{0,3}\[([^\]]+)\]:\s*<?([^\s>]+)>?/gm;
        while ((m = defRe.exec(text)) !== null) defs[m[1].toLowerCase()] = m[2];
        var refRe = /!\[[^\]]*\]\[([^\]]*)\]/g;
        while ((m = refRe.exec(text)) !== null) {
            var key = (m[1] || '').toLowerCase();
            if (defs[key]) found.push(defs[key]);
        }

        return found;
    }

    function variants(raw) {
        var set = new Set();
        set.add(raw);
        try { set.add(encodeURI(raw)); } catch (e) { /* ignore */ }
        set.add(raw.replace(/&/g, '&amp;').replace(/"/g, '&quot;'));
        return set;
    }

    // -------------------------------------------------------------------
    // 异步读取：Markdown → 缓存
    // -------------------------------------------------------------------
    function prepare(markdown, path) {
        if (path && path !== docPath) {
            // 换文档时旧文档的相对路径不再有意义
            docPath = path;
            generation++;
            cache.clear();
            missing.clear();
            refreshStyle();
        } else if (!docPath && path) {
            docPath = path;
        }
        var gen = generation;

        var pending = [];
        var seen = Object.create(null);
        collect(markdown).forEach(function (raw) {
            var abs = resolvePath(raw, docPath);
            if (!abs) return;
            var key = abs.toLowerCase();
            if (seen[key] || cache.has(key) || missing.has(key)) return;
            seen[key] = true;
            pending.push({ key: key, path: abs, raw: normalize(raw) });
        });
        if (!pending.length) return Promise.resolve(0);

        var loaded = 0;
        function next() {
            if (!pending.length) return Promise.resolve();
            var item = pending.shift();
            return Bridge.invoke('read_image', { path: item.path }).then(function (res) {
                if (gen !== generation) return Promise.resolve();  // 文档已切换，丢弃旧结果
                if (res && res.ok && res.base64) {
                    var v = variants(item.raw);
                    var old = cache.get(item.key);
                    if (old) { old.variants.forEach(function (x) { v.add(x); }); }
                    cache.set(item.key, {
                        dataUrl: 'data:' + (res.mime || 'image/png') + ';base64,' + res.base64,
                        variants: v
                    });
                    loaded++;
                } else {
                    missing.add(item.key);
                }
                return next();
            });
        }

        var workers = [];
        for (var i = 0; i < Math.min(MAX_WORKERS, pending.length); i++) workers.push(next());
        return Promise.all(workers).then(function () {
            if (gen !== generation) return 0;
            while (cache.size > MAX_ENTRIES) cache.delete(cache.keys().next().value);
            refreshStyle();
            return loaded;
        });
    }

    // -------------------------------------------------------------------
    // 同步变换：供 Vditor 的 preview.transform 与导出 HTML 使用
    // -------------------------------------------------------------------
    function transform(html) {
        if (!html || !cache.size || !docPath) return html;
        var box = document.createElement('div');
        box.innerHTML = html;
        var imgs = box.querySelectorAll('img');
        for (var i = 0; i < imgs.length; i++) {
            var img = imgs[i];
            ['src', 'data-src'].forEach(function (attr) {
                var value = img.getAttribute(attr);
                if (!value || value.indexOf('data:') === 0) return;
                var abs = resolvePath(value, docPath);
                if (!abs) return;
                var entry = cache.get(abs.toLowerCase());
                if (!entry) return;
                img.setAttribute(attr, entry.dataUrl);
                entry.variants.add(normalize(value));
            });
        }
        return box.innerHTML;
    }

    // -------------------------------------------------------------------
    // CSS 覆盖：让 IR / WYSIWYG 里的 img 显示，同时保持 src 属性不变
    // -------------------------------------------------------------------
    function cssString(s) {
        return '"' + String(s).replace(/\\/g, '\\\\').replace(/"/g, '\\"').replace(/\n/g, '\\a ') + '"';
    }

    function refreshStyle() {
        var el = document.getElementById(STYLE_ID);
        if (!cache.size) {
            if (el) el.remove();
            return;
        }
        if (!el) {
            el = document.createElement('style');
            el.id = STYLE_ID;
            document.head.appendChild(el);
        }
        var rules = [];
        cache.forEach(function (entry) {
            var selectors = [];
            entry.variants.forEach(function (v) {
                if (!v) return;
                selectors.push('img[src=' + cssString(v) + ']');
                selectors.push('img[data-src=' + cssString(v) + ']');
            });
            if (selectors.length) {
                rules.push(selectors.join(',') + '{content:url(' + cssString(entry.dataUrl) + ')}');
            }
        });
        el.textContent = rules.join('\n');
    }

    function clear() {
        docPath = '';
        generation++;
        cache.clear();
        missing.clear();
        refreshStyle();
    }

    window.JmarkLocalImages = {
        prepare: prepare,
        transform: transform,
        refreshStyle: refreshStyle,
        clear: clear
    };
})();
