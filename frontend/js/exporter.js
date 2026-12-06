/**
 * 导出：HTML（自包含，含正文样式）、纯文本、以及打印辅助。
 * Markdown → HTML 的转换统一走 Vditor 内部的 Lute（保证导出的 HTML 与预览完全一致）。
 */
(function () {
    'use strict';

    var PRINT_ROOT_ID = 'jmark-print-root';

    function esc(text) {
        return String(text == null ? '' : text)
            .replace(/&/g, '&amp;')
            .replace(/</g, '&lt;')
            .replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;');
    }

    /**
     * 用 Vditor 实例的 Lute 做 md → html，保留标题 ID / 表格 / 公式等。
     * @param {object} vditor Vditor 实例
     * @param {string} markdown
     */
    function mdToHtml(vditor, markdown) {
        try {
            if (vditor && vditor.vditor && vditor.vditor.lute) {
                return vditor.vditor.lute.Md2HTML(markdown || '');
            }
            if (window.Lute && window.Lute.New) {
                return window.Lute.New().Md2HTML(markdown || '');
            }
        } catch (e) {
            console.warn('[export] lute md2html failed', e);
        }
        // 极端兜底：转义后按段落呈现，至少不会丢失文本
        return (markdown || '').split(/\n{2,}/).map(function (p) {
            return '<p>' + esc(p) + '</p>';
        }).join('\n');
    }

    /** 正文样式：导出文件不依赖任何外部资源，字体走系统字体栈 */
    function contentCss(opts) {
        var dark = !!opts.dark;
        var font = opts.fontFamily || '-apple-system, "Segoe UI", "Microsoft YaHei", "PingFang SC", sans-serif';
        var mono = opts.monoFamily || '"Cascadia Code", Consolas, "Courier New", monospace';
        var fg = dark ? '#e6e8ee' : '#23252b';
        var bg = dark ? '#1b1d23' : '#ffffff';
        var muted = dark ? '#a4abb8' : '#6b7280';
        var line = dark ? '#333846' : '#e6e8ee';
        var codeBg = dark ? '#22262f' : '#f5f6f9';
        var link = dark ? '#7f9bff' : '#2f5bea';
        return [
            '*,*::before,*::after{box-sizing:border-box}',
            'html{-webkit-text-size-adjust:100%}',
            'body{margin:0;padding:0;background:' + bg + ';color:' + fg + ';font-family:' + font + ';font-size:16px;line-height:1.75;-webkit-font-smoothing:antialiased}',
            '.jmark-doc{max-width:' + (opts.maxWidth || 820) + 'px;margin:0 auto;padding:48px 28px 96px}',
            '.jmark-doc h1,.jmark-doc h2,.jmark-doc h3,.jmark-doc h4,.jmark-doc h5,.jmark-doc h6{line-height:1.35;margin:1.6em 0 .7em;font-weight:650}',
            '.jmark-doc h1{font-size:2em;margin-top:0;padding-bottom:.35em;border-bottom:1px solid ' + line + '}',
            '.jmark-doc h2{font-size:1.5em;padding-bottom:.3em;border-bottom:1px solid ' + line + '}',
            '.jmark-doc h3{font-size:1.25em}',
            '.jmark-doc h4{font-size:1.1em}',
            '.jmark-doc p{margin:0 0 1em}',
            '.jmark-doc a{color:' + link + ';text-decoration:none}',
            '.jmark-doc a:hover{text-decoration:underline}',
            '.jmark-doc img{max-width:100%;height:auto;border-radius:4px}',
            '.jmark-doc hr{border:0;border-top:1px solid ' + line + ';margin:2em 0}',
            '.jmark-doc blockquote{margin:0 0 1em;padding:.2em 1em;color:' + muted + ';border-left:3px solid ' + line + '}',
            '.jmark-doc ul,.jmark-doc ol{margin:0 0 1em;padding-left:1.6em}',
            '.jmark-doc li{margin:.25em 0}',
            '.jmark-doc li>input[type=checkbox]{margin-right:.45em}',
            '.jmark-doc table{border-collapse:collapse;width:100%;margin:0 0 1.2em;font-size:.95em;display:block;overflow-x:auto}',
            '.jmark-doc th,.jmark-doc td{border:1px solid ' + line + ';padding:7px 11px;text-align:left}',
            '.jmark-doc th{background:' + codeBg + ';font-weight:600}',
            '.jmark-doc code{font-family:' + mono + ';font-size:.9em;background:' + codeBg + ';border-radius:4px;padding:.15em .4em}',
            '.jmark-doc pre{margin:0 0 1.2em;padding:14px 16px;background:' + codeBg + ';border-radius:8px;overflow-x:auto;line-height:1.6}',
            '.jmark-doc pre code{background:none;padding:0;font-size:.88em}',
            '.jmark-doc kbd{font-family:' + mono + ';font-size:.85em;border:1px solid ' + line + ';border-bottom-width:2px;border-radius:4px;padding:.1em .4em;background:' + codeBg + '}',
            '.jmark-doc .katex-display{overflow-x:auto;overflow-y:hidden;padding:2px 0}',
            '.jmark-doc .footnotes{font-size:.9em;color:' + muted + '}',
            '.jmark-doc .jmark-meta{color:' + muted + ';font-size:.8em;margin:0 0 2em;padding-bottom:1em;border-bottom:1px solid ' + line + '}',
            '@media (max-width:640px){.jmark-doc{padding:24px 16px 64px}}',
            '@media print{body{background:#fff !important;color:#000 !important}.jmark-doc{max-width:none;padding:0}a{color:#000 !important;text-decoration:underline}}'
        ].join('\n');
    }

    /**
     * 生成自包含 HTML 文档。
     * @param {string} title 文档标题（<title> 与导出文件名基名）
     * @param {string} html  已经由 Lute 转好的正文 HTML
     * @param {object} opts  { dark, maxWidth, sourcePath }
     */
    function buildHtmlDocument(title, html, opts) {
        opts = opts || {};
        var meta = [];
        meta.push('<meta charset="utf-8">');
        meta.push('<meta name="viewport" content="width=device-width,initial-scale=1">');
        meta.push('<meta name="generator" content="Jmark (Vditor + TauriCPP)">');
        if (opts.sourcePath) {
            meta.push('<meta name="jmark-source" content="' + esc(opts.sourcePath) + '">');
        }
        return [
            '<!DOCTYPE html>',
            '<html lang="zh-CN">',
            '<head>',
            meta.join('\n'),
            '<title>' + esc(title || '未命名') + '</title>',
            '<style>',
            contentCss(opts),
            '</style>',
            '</head>',
            '<body>',
            '<article class="jmark-doc">',
            html || '',
            '</article>',
            '</body>',
            '</html>',
            ''
        ].join('\n');
    }

    /** 纯文本导出：去掉 Markdown 标记，保留可读的段落结构 */
    function mdToPlainText(markdown) {
        var lines = String(markdown || '').replace(/\r\n?/g, '\n').split('\n');
        var out = [];
        var inFence = false;
        lines.forEach(function (line) {
            if (/^\s*(```|~~~)/.test(line)) {
                inFence = !inFence;
                return;  // 围栏行本身丢弃，代码内容保留
            }
            if (inFence) {
                out.push(line);
                return;
            }
            var text = line
                .replace(/^\s{0,3}#{1,6}\s+/, '')                 // 标题
                .replace(/^\s{0,3}>\s?/, '')                       // 引用
                .replace(/^\s*([-*+]|\d+\.)\s+\[[ xX]\]\s+/, '')   // 任务列表
                .replace(/^\s*([-*+]|\d+\.)\s+/, '')               // 列表
                .replace(/^\s*([-*_])\1{2,}\s*$/, '')              // 分隔线
                .replace(/!\[([^\]]*)\]\([^)]*\)/g, '$1')          // 图片 → 替代文本
                .replace(/\[([^\]]*)\]\([^)]*\)/g, '$1')           // 链接 → 文本
                .replace(/`{1,3}([^`]*)`{1,3}/g, '$1')             // 行内代码
                .replace(/(\*\*|__)(.*?)\1/g, '$2')                // 粗体
                .replace(/(\*|_)(.*?)\1/g, '$2')                   // 斜体
                .replace(/~~(.*?)~~/g, '$1')                       // 删除线
                .replace(/<[^>]+>/g, '');                          // 内联 HTML
            out.push(text.replace(/\s+$/, ''));
        });
        return out.join('\n').replace(/\n{3,}/g, '\n\n').trim() + '\n';
    }

    /**
     * 打印：把正文挂到一个干净的打印容器里，避免工具栏/状态栏进入打印结果。
     * Vditor 的 sv 模式自带打印样式，这里统一处理三种模式。
     */
    function printDocument(title, html) {
        var old = document.getElementById(PRINT_ROOT_ID);
        if (old) old.remove();

        var root = document.createElement('div');
        root.id = PRINT_ROOT_ID;
        root.innerHTML = html || '';
        document.body.appendChild(root);
        document.body.classList.add('jmark-printing');

        var prevTitle = document.title;
        document.title = title || prevTitle;

        var cleanup = function () {
            document.body.classList.remove('jmark-printing');
            document.title = prevTitle;
            var node = document.getElementById(PRINT_ROOT_ID);
            if (node) node.remove();
            window.removeEventListener('afterprint', cleanup);
        };
        window.addEventListener('afterprint', cleanup);

        try {
            window.print();
        } finally {
            // 部分环境下 afterprint 不触发，兜底延迟清理
            setTimeout(cleanup, 3000);
        }
    }

    window.Exporter = {
        mdToHtml: mdToHtml,
        buildHtmlDocument: buildHtmlDocument,
        contentCss: contentCss,
        mdToPlainText: mdToPlainText,
        printDocument: printDocument
    };
})();
