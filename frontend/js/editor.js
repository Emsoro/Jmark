/**
 * Vditor 封装层。
 *
 * 目的：
 * 1. 把 Vditor 的全部配置集中在一处，业务代码只与本模块交互；
 * 2. 资源全部走本地 vendor/ 目录（cdn 选项指向相对路径），完全离线可用；
 * 3. 提供切换编辑模式 / 主题 / 字号 / 宽度 / 大纲的稳定接口。
 */
(function () {
    'use strict';

    var CDN = 'vendor/vditor';
    var LUTE_PATH = CDN + '/dist/js/lute/lute.min.js';
    var CONTENT_THEME_PATH = CDN + '/dist/css/content-theme';

    var MODE_LABEL = { ir: '即时渲染', wysiwyg: '所见即所得', sv: '分屏预览' };

    /** 工具栏：只保留对桌面 Markdown 编辑有用的项，去掉上传/录音等依赖服务端的入口 */
    function buildToolbar() {
        return [
            'headings',
            'bold', 'italic', 'strike',
            '|',
            'list', 'ordered-list', 'check', 'outdent', 'indent',
            '|',
            'quote', 'line', 'code', 'inline-code',
            '|',
            'link', 'table',
            {
                name: 'insert-image',
                tip: '插入图片（本地文件转内嵌）',
                tipPosition: 'n',
                icon: '<svg viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linejoin="round"><rect x="2.6" y="4" width="14.8" height="12" rx="2"/><circle cx="7" cy="8.2" r="1.3"/><path d="M3.4 14.2 8 10.2l3 2.6 2.4-1.9 2.9 2.6"/></svg>',
                click: function () {
                    if (window.Jmark && window.Jmark.insertImage) window.Jmark.insertImage();
                }
            },
            '|',
            'undo', 'redo',
            '|',
            'edit-mode',
            {
                // 必须用内置名 "more"：Vditor 只对内置菜单名走子菜单渲染分支，
                // 自定义名会被当成普通按钮并调用不存在的 click 回调。
                name: 'more',
                tip: '更多',
                tipPosition: 'nw',
                toolbar: ['outline', 'both', 'preview', 'fullscreen', 'emoji', 'content-theme', 'code-theme', 'devtools', 'info', 'help']
            }
        ];
    }

    function JmarkEditor() {
        this.vditor = null;
        this.host = null;
        this.mode = 'ir';
        this.themeDark = false;
        this.contentTheme = 'light';
        this.codeTheme = 'github';
        this.outlineEnabled = false;
        this.typewriter = false;
        this.onInput = null;
        // onReady 每次重建都会触发（切换模式会重建实例），只放“每次都要做的事”；
        // onFirstReady 仅首次挂载后触发一次，用于恢复会话等一次性初始化。
        this.onReady = null;
        this.onFirstReady = null;
        this._hasBeenReady = false;
        this._initialValue = '';
        this._pendingValue = null;
        this._generation = 0;   // 每次重建自增，用于丢弃旧实例的迟到回调
    }

    JmarkEditor.prototype.mount = function (host, opts) {
        opts = opts || {};
        this.host = host;
        this.mode = opts.mode || this.mode;
        this._initialValue = opts.value || '';
        this._create();
    };

    JmarkEditor.prototype._create = function () {
        var self = this;
        this._generation++;
        var gen = this._generation;

        if (this.vditor) {
            try { this.vditor.destroy(); } catch (e) { /* ignore */ }
            this.vditor = null;
        }
        this.host.innerHTML = '';

        var options = {
            cdn: CDN,
            _lutePath: LUTE_PATH,
            mode: this.mode,
            value: this._pendingValue != null ? this._pendingValue : this._initialValue,
            height: '100%',
            minHeight: 200,
            width: '100%',
            placeholder: '开始写点什么…  支持 Markdown、数学公式、表格、任务列表',
            lang: 'zh_CN',
            icon: 'ant',
            theme: this.themeDark ? 'dark' : 'classic',
            cache: { enable: false },
            // 计数器由应用状态栏统一展示，关闭 Vditor 自带的角标，避免重复
            counter: { enable: false },
            outline: {
                enable: !!this.outlineEnabled,
                position: 'left'
            },
            typewriterMode: !!this.typewriter,
            toolbar: buildToolbar(),
            toolbarConfig: { hide: false, pin: true },
                preview: {
                    delay: 200,
                    maxWidth: Number(this.contentWidth || 820),
                    mode: 'both',
                hljs: {
                    enable: true,
                    lineNumber: false,
                    style: this.codeTheme
                },
                markdown: {
                    autoSpace: true,
                    callout: true,
                    footnotes: true,
                    mark: true,
                    sup: true,
                    sub: true,
                    toc: true,
                    sanitize: false        // 本地编辑器，允许内联 HTML / SVG
                },
                math: { engine: 'KaTeX', inlineDigit: true },
                theme: {
                    current: this.contentTheme,
                    path: CONTENT_THEME_PATH
                },
                render: { media: { enable: true } }
            },
            after: function () {
                if (gen !== self._generation) return;
                self._afterReady();
            },
            input: function () {
                if (gen !== self._generation) return;
                if (self.onInput) self.onInput();
            },
            focus: function () {
                if (gen !== self._generation) return;
                if (self.onFocus) self.onFocus();
            },
            blur: function () {
                if (gen !== self._generation) return;
                if (self.onBlur) self.onBlur();
            },
            select: function () {
                if (gen !== self._generation) return;
                if (self.onSelect) self.onSelect();
            },
            unSelect: function () {
                if (gen !== self._generation) return;
                if (self.onSelect) self.onSelect();
            },
            keydown: function (event) {
                if (gen !== self._generation) return;
                if (self.onKeydown) self.onKeydown(event);
            },
            // 本地图片：交给应用层用原生对话框/文件读取，转成内嵌图片插入
            upload: {
                max: 24 * 1024 * 1024,
                accept: 'image/*',
                multiple: true,
                handler: function (files) {
                    if (window.Jmark && window.Jmark.handleImageFiles) {
                        window.Jmark.handleImageFiles(files);
                    }
                    return null;
                }
            },
            customRenders: []
        };

        try {
            this.vditor = new Vditor(this.host, options);
        } catch (e) {
            console.error('[editor] create failed', e);
            this.host.innerHTML = '<div class="editor-error">编辑器初始化失败：' + (e && e.message ? e.message : e) + '</div>';
        }
    };

    JmarkEditor.prototype._afterReady = function () {
        this._pendingValue = null;
        this.applyTypography();
        this.applyOutlineWidth();
        if (this.onReady) this.onReady();
        if (!this._hasBeenReady) {
            this._hasBeenReady = true;
            if (this.onFirstReady) this.onFirstReady();
        }
    };

    /** 正文样式开关：字号与最大宽度改完立刻生效 */
    JmarkEditor.prototype.applyTypography = function () {
        var root = document.documentElement;
        var fs = Number(this.fontSize || 15);
        var width = Number(this.contentWidth || 820);
        root.style.setProperty('--editor-font-size', fs + 'px');
        root.style.setProperty('--editor-width', width + 'px');

        var host = this.host;
        if (!host) return;

        // Vditor 把正文宽度做成“两侧均分留白”（padding = (容器宽 - maxWidth) / 2），
        // 只在窗口尺寸变化时重算；这里按同样的规则手动同步，改设置即时生效。
        var targets = host.querySelectorAll('.vditor-wysiwyg, .vditor-ir');
        for (var i = 0; i < targets.length; i++) {
            var parent = targets[i].parentElement;
            if (!parent) continue;
            var side = Math.max(10, (parent.clientWidth - width) / 2);
            targets[i].style.padding = '10px ' + side + 'px';
        }

        var resets = host.querySelectorAll('.vditor-reset');
        for (var j = 0; j < resets.length; j++) {
            resets[j].style.fontSize = fs + 'px';
            if (resets[j].classList.contains('vditor-preview')) {
                resets[j].style.maxWidth = width + 'px';
            }
        }

        if (this.vditor && this.vditor.vditor && this.vditor.vditor.options) {
            try { this.vditor.vditor.options.preview.maxWidth = width; } catch (e) { /* ignore */ }
        }
    };

    /** 大纲展开时左侧会有面板，正文区域收窄由 Vditor 自行处理，这里只记录状态 */
    JmarkEditor.prototype.applyOutlineWidth = function () {
        if (!this.host) return;
        this.host.classList.toggle('has-outline', !!this.outlineEnabled);
    };

    // ---- 内容读写 ----
    JmarkEditor.prototype.getValue = function () {
        if (!this.vditor) return this._pendingValue != null ? this._pendingValue : this._initialValue;
        try { return this.vditor.getValue(); } catch (e) { return ''; }
    };

    JmarkEditor.prototype.setValue = function (markdown, clearStack) {
        if (!this.vditor) {
            this._pendingValue = markdown;
            this._initialValue = markdown;
            return;
        }
        try {
            this.vditor.setValue(markdown || '', !!clearStack);
        } catch (e) {
            console.warn('[editor] setValue failed', e);
        }
    };

    JmarkEditor.prototype.getHTML = function () {
        if (!this.vditor) return '';
        try { return this.vditor.getHTML(); } catch (e) { return ''; }
    };

    JmarkEditor.prototype.focus = function () {
        if (this.vditor) {
            try { this.vditor.focus(); } catch (e) { /* ignore */ }
        }
    };

    JmarkEditor.prototype.insertMD = function (md) {
        if (this.vditor) {
            try { this.vditor.insertMD(md); } catch (e) { console.warn(e); }
        }
    };

    JmarkEditor.prototype.tip = function (text, time) {
        if (this.vditor) {
            try { this.vditor.tip(text, time); } catch (e) { /* ignore */ }
        }
    };

    // ---- 模式切换：重建实例，保留内容与滚动位置 ----
    JmarkEditor.prototype.setMode = function (mode) {
        if (!mode || mode === this.mode) return;
        var value = this.getValue();
        var scrollEl = this._activeScrollEl();
        var scrollTop = scrollEl ? scrollEl.scrollTop : 0;

        this.mode = mode;
        this._pendingValue = value;
        this._initialValue = value;
        this._create();

        var self = this;
        // after() 里会清掉 pending，因此用 setTimeout 在渲染后恢复滚动
        setTimeout(function () {
            var el = self._activeScrollEl();
            if (el) el.scrollTop = scrollTop;
        }, 120);
    };

    JmarkEditor.prototype._activeScrollEl = function () {
        if (!this.host) return null;
        var sel = this.mode === 'sv' ? '.vditor-sv' : (this.mode === 'wysiwyg' ? '.vditor-wysiwyg' : '.vditor-ir');
        return this.host.querySelector(sel) || this.host.querySelector('.vditor-content');
    };

    // ---- 主题 ----
    JmarkEditor.prototype.setTheme = function (dark) {
        this.themeDark = !!dark;
        if (!this.vditor) return;
        try {
            this.vditor.setTheme(
                dark ? 'dark' : 'classic',
                this.contentTheme,
                this.codeTheme,
                CONTENT_THEME_PATH
            );
        } catch (e) {
            console.warn('[editor] setTheme failed', e);
        }
    };

    JmarkEditor.prototype.setContentTheme = function (name) {
        this.contentTheme = name || 'light';
        this.setTheme(this.themeDark);
    };

    JmarkEditor.prototype.setCodeTheme = function (name) {
        this.codeTheme = name || 'github';
        this.setTheme(this.themeDark);
    };

    // ---- 视图选项 ----
    JmarkEditor.prototype.setOutline = function (enabled) {
        this.outlineEnabled = !!enabled;
        if (!this.vditor) return;
        try {
            this.vditor.vditor.outline.toggle(this.vditor.vditor, this.outlineEnabled);
        } catch (e) {
            console.warn('[editor] outline toggle failed', e);
        }
        this.applyOutlineWidth();
    };

    JmarkEditor.prototype.toggleOutline = function () {
        this.setOutline(!this.outlineEnabled);
        return this.outlineEnabled;
    };

    JmarkEditor.prototype.setTypewriter = function (enabled) {
        this.typewriter = !!enabled;
        if (!this.vditor) return;
        try {
            this.vditor.vditor.options.typewriterMode = this.typewriter;
        } catch (e) { /* ignore */ }
    };

    // ---- 光标位置（行 / 列） ----
    JmarkEditor.prototype.getCursorLineCol = function () {
        if (!this.vditor) return { line: 1, col: 1 };
        var v = this.vditor.vditor;
        if (this.mode === 'sv' && v.sv && v.sv.element) {
            var text = v.sv.element.value || '';
            var pos = v.sv.element.selectionStart || 0;
            var before = text.slice(0, pos);
            var line = before.split('\n').length;
            var col = pos - before.lastIndexOf('\n');
            return { line: line, col: col };
        }
        // IR / WYSIWYG：把编辑区起点到光标之间的内容拼成文本来算行列
        try {
            var el = this.mode === 'wysiwyg'
                ? (v.wysiwyg && v.wysiwyg.element)
                : (v.ir && v.ir.element);
            var sel = window.getSelection();
            if (!el || !sel || sel.rangeCount === 0) return { line: 1, col: 1 };
            var range = sel.getRangeAt(0).cloneRange();
            if (!el.contains(range.startContainer)) return { line: 1, col: 1 };
            var pre = document.createRange();
            pre.selectNodeContents(el);
            pre.setEnd(range.startContainer, range.startOffset);
            var textBefore = pre.toString();
            var lines = textBefore.split('\n');
            return { line: lines.length, col: lines[lines.length - 1].length + 1 };
        } catch (e) {
            return { line: 1, col: 1 };
        }
    };

    // ---- 查找 / 替换（基于 Markdown 源码，跨模式行为一致） ----
    JmarkEditor.prototype.find = function (needle, opts) {
        if (!needle) return { total: 0, index: -1, marks: [] };
        var text = this.getValue();
        var flags = 'g' + (opts && opts.caseSensitive ? '' : 'i');
        var pattern = needle.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
        if (opts && opts.wholeWord) pattern = '(?<![\\w-])' + pattern + '(?![\\w-])';
        var re;
        try { re = new RegExp(pattern, flags); } catch (e) { re = new RegExp(needle.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'), flags); }
        var marks = [];
        var m;
        while ((m = re.exec(text)) !== null) {
            marks.push({ start: m.index, end: m.index + m[0].length });
            if (m[0].length === 0) re.lastIndex++;
            if (marks.length > 5000) break;
        }
        return { total: marks.length, marks: marks };
    };

    JmarkEditor.prototype.replaceAll = function (needle, replacement, opts) {
        if (!needle) return { ok: false, count: 0 };
        var text = this.getValue();
        var flags = 'g' + (opts && opts.caseSensitive ? '' : 'i');
        var pattern = needle.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
        if (opts && opts.wholeWord) pattern = '(?<![\\w-])' + pattern + '(?![\\w-])';
        var re;
        try { re = new RegExp(pattern, flags); } catch (e) { return { ok: false, count: 0 }; }
        var count = 0;
        var next = text.replace(re, function () { count++; return replacement; });
        if (count === 0) return { ok: true, count: 0 };
        this.setValue(next, false);
        return { ok: true, count: count };
    };

    JmarkEditor.prototype.replaceOne = function (needle, replacement, opts) {
        // 以 Markdown 源码替换第一个匹配，再用新值整体刷新
        if (!needle) return { ok: false };
        var text = this.getValue();
        var flags = (opts && opts.caseSensitive ? '' : 'i');
        var pattern = needle.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
        if (opts && opts.wholeWord) pattern = '(?<![\\w-])' + pattern + '(?![\\w-])';
        var re;
        try { re = new RegExp(pattern, flags); } catch (e) { return { ok: false }; }
        var m = re.exec(text);
        if (!m) return { ok: false };
        var next = text.slice(0, m.index) + replacement + text.slice(m.index + m[0].length);
        this.setValue(next, false);
        return { ok: true };
    };

    JmarkEditor.prototype.scrollToText = function (needle, opts) {
        // 定位到匹配位置：借助 Vditor 把 Markdown 转成块级结构后按文本查找
        var host = this.host;
        if (!host) return false;
        var value = this.getValue();
        var flags = opts && opts.caseSensitive ? '' : 'i';
        var idx = value.search(new RegExp(needle.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'), flags));
        if (idx < 0) return false;
        // 粗定位：按匹配点之前出现的段落序号滚动（精确到块）
        var blockIndex = value.slice(0, idx).split(/\n{2,}/).length - 1;
        var sel = this.mode === 'sv' ? '.vditor-sv' : (this.mode === 'wysiwyg' ? '.vditor-wysiwyg' : '.vditor-ir');
        var scroller = host.querySelector(sel) || host.querySelector('.vditor-content');
        if (!scroller) return false;
        var blocks = scroller.children;
        var target = blocks[Math.min(blockIndex, blocks.length - 1)];
        if (target && target.scrollIntoView) {
            target.scrollIntoView({ block: 'center', behavior: 'smooth' });
            return true;
        }
        return false;
    };

    JmarkEditor.prototype.destroy = function () {
        if (this.vditor) {
            try { this.vditor.destroy(); } catch (e) { /* ignore */ }
            this.vditor = null;
        }
    };

    JmarkEditor.prototype.getVditorInstance = function () {
        return this.vditor;
    };

    window.JmarkEditor = JmarkEditor;
    window.JmarkEditor.MODE_LABEL = MODE_LABEL;
})();
