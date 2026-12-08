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
            {
                // 大纲开关：固定在工具栏最左侧，点一下展开、再点折叠。
                // 放在数组首位以保证 DOM 顺序也在最前 —— 工具栏窄到需要横向滚动时，
                // 靠前的项始终在初始可视区内，不会被挤出屏幕。
                // 用自定义项而不是内置 'outline'，是为了让它始终可见并自带选中态
                // （内置 outline 藏在「更多」子菜单里，且不反映当前状态）。
                // 注意：自定义项只认 name / icon / click，className 无效，
                // 选中态通过 [data-type] 属性选择器在 CSS 里表达。
                name: 'jmark-outline-toggle',
                tip: '大纲',
                // 在最左边，用 nw 让提示框向左下展开，避免溢出到窗口外
                tipPosition: 'nw',
                // 普通三横线菜单图标；stroke-width 在 app.css 里显式还原，
                // 否则会被 Vditor 的 `.vditor-toolbar__item svg { stroke-width:0 }` 擦掉。
                icon: '<svg viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round">'
                    + '<path d="M3 5h14M3 10h14M3 15h14"/>'
                    + '</svg>',
                click: function () {
                    if (window.Jmark && window.Jmark.toggleOutline) {
                        window.Jmark.toggleOutline();
                    }
                }
            },
            '|',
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
                // 实心「相框 + 山 + 太阳」，比细线图标在 15px 下更醒目；
                // fill 也不受 Vditor 的 stroke-width:0 影响。
                icon: '<svg viewBox="0 0 1024 1024" fill="currentColor">'
                    + '<path d="M928 160H96c-17.7 0-32 14.3-32 32v640c0 17.7 14.3 32 32 32h832c17.7 0 32-14.3 32-32V192c0-17.7-14.3-32-32-32zm-40 632H136V232h752v560zM640 416c0-53-43-96-96-96s-96 43-96 96 43 96 96 96 96-43 96-96zM232 760h560L576 544 464 656l-78-78-154 182z"/>'
                    + '</svg>',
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
        this._tipEl = null;     // 工具栏悬浮提示（挂到 body，避免被工具栏裁掉）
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
        this._hideTip();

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
            // 外壳的「深色」只允许影响大纲与状态栏。这里必须固定 classic：
            // 传 dark 会让 Vditor 给根节点挂 .vditor--dark，并把 dark 主题传给
            // Mermaid / ECharts，导致浅色纸张上出现浅色图表文字（切模式时尤其明显）。
            theme: 'classic',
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
                    // 清空设备切换条（Desktop / Tablet / Mobile）。
                    // Vditor 默认给 ['desktop','tablet','mobile','mp-wechat','zhihu']，
                    // 那几个设备宽度对桌面端 Markdown 编辑器没有意义，
                    // 空数组时 Vditor 连容器都不渲染，预览直接按 maxWidth 排。
                    actions: [],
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
                render: { media: { enable: true } },
                // 相对路径图片按当前文档目录解析成 data: URL 后再渲染。
                // 只作用于预览 HTML，不改动 Markdown 源码。
                transform: function (html) {
                    return window.JmarkLocalImages
                        ? window.JmarkLocalImages.transform(html)
                        : html;
                }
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
        this.syncOutlineButton();
        this._bindTooltips();
        this._fixToolbarIcons();
        if (this.onReady) this.onReady();
        if (!this._hasBeenReady) {
            this._hasBeenReady = true;
            if (this.onFirstReady) this.onFirstReady();
        }
    };

    /** 撤销 / 重做换成半圆拐弯箭头，Vditor 自带的整圆箭头辨识度低 */
    JmarkEditor.prototype._fixToolbarIcons = function () {
        if (!this.host) return;
        var icons = {
            undo: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" '
                + 'stroke-linecap="round" stroke-linejoin="round">'
                + '<path d="M9 14 4 9l5-5"/><path d="M4 9h10.5a5.5 5.5 0 0 1 0 11H11"/></svg>',
            redo: '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" '
                + 'stroke-linecap="round" stroke-linejoin="round">'
                + '<path d="M15 14 20 9l-5-5"/><path d="M20 9H9.5A5.5 5.5 0 0 0 9.5 20H13"/></svg>'
        };
        Object.keys(icons).forEach(function (name) {
            var btn = this.host.querySelector('button[data-type="' + name + '"]');
            if (btn && !btn.classList.contains('jmark-icon-fixed')) {
                btn.innerHTML = icons[name];
                btn.classList.add('jmark-icon-fixed');
            }
        }, this);
    };

    /* ------------------------------------------------------------------
       工具栏悬浮提示

       Vditor 用 CSS 伪元素 + aria-label 做提示，但工具栏为了单行横向滚动
       设了 overflow-y:hidden，向上/向下的伪元素会被整条裁掉。这里改成
       把提示挂到 body 上定位，既不受裁剪影响，也能统一配色。
       ------------------------------------------------------------------ */
    JmarkEditor.prototype._bindTooltips = function () {
        var toolbar = this.host && this.host.querySelector('.vditor-toolbar');
        if (!toolbar || toolbar._jmarkTipBound) return;
        toolbar._jmarkTipBound = true;
        var self = this;

        toolbar.addEventListener('mouseover', function (e) {
            var btn = e.target.closest && e.target.closest('button');
            if (btn) self._showTip(btn);
        });
        toolbar.addEventListener('mouseout', function (e) {
            var btn = e.target.closest && e.target.closest('button');
            if (btn && !btn.contains(e.relatedTarget)) self._hideTip();
        });
        toolbar.addEventListener('focusin', function (e) {
            var btn = e.target.closest && e.target.closest('button');
            if (btn) self._showTip(btn);
        });
        toolbar.addEventListener('focusout', function () { self._hideTip(); });
        toolbar.addEventListener('scroll', function () { self._hideTip(); });
    };

    JmarkEditor.prototype._showTip = function (btn) {
        var label = btn.getAttribute('aria-label') || btn.getAttribute('title') || '';
        if (!label) return;
        var el = this._tipEl;
        if (!el) {
            el = document.createElement('div');
            el.className = 'jmark-tip';
            document.body.appendChild(el);
            this._tipEl = el;
        }
        el.textContent = label;
        el.classList.add('show');

        var r = btn.getBoundingClientRect();
        var w = el.offsetWidth;
        var h = el.offsetHeight;
        var left = Math.max(8, Math.min(window.innerWidth - w - 8, r.left + r.width / 2 - w / 2));
        var top = r.top - h - 6;
        if (top < 8) top = r.bottom + 6;
        el.style.left = left + 'px';
        el.style.top = top + 'px';
    };

    JmarkEditor.prototype._hideTip = function () {
        if (this._tipEl) this._tipEl.classList.remove('show');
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

        if (this.vditor && this.vditor.vditor && this.vditor.vditor.options) {
            try { this.vditor.vditor.options.preview.maxWidth = width; } catch (e) { /* ignore */ }
        }

        // Vditor 把正文宽度做成“两侧均分留白”（padding = (容器宽 - maxWidth) / 2），
        // 而且这个 padding 是写在 pre.vditor-reset 上的（不是外层 .vditor-ir 容器）。
        // 以前改外层容器，会和 Vditor 的内层 padding 叠加，宽窗口下正文被挤成一条。
        // after() 触发时布局可能还没稳定（clientWidth 为 0），放到下一帧量尺寸。
        var applyPadding = function () {
            var targets = host.querySelectorAll('.vditor-wysiwyg > .vditor-reset, .vditor-ir > .vditor-reset');
            var minSide = window.innerWidth <= 520 ? 10 : 35;
            for (var i = 0; i < targets.length; i++) {
                var parent = targets[i].parentElement;
                if (!parent || !parent.clientWidth) continue;
                var side = Math.max(minSide, (parent.clientWidth - width) / 2);
                targets[i].style.padding = '10px ' + side + 'px';
                // Vditor 打字机模式会在正文尾部留半屏占位，滚到底还能继续滚。
                // CSS 里已用 !important 把占位高度压成 0，这里顺手清掉内联变量。
                targets[i].style.removeProperty('--editor-bottom');
            }
        };
        if (window.requestAnimationFrame) window.requestAnimationFrame(applyPadding);
        else applyPadding();

        var resets = host.querySelectorAll('.vditor-reset');
        for (var j = 0; j < resets.length; j++) {
            resets[j].style.fontSize = fs + 'px';
            if (resets[j].classList.contains('vditor-preview')) {
                resets[j].style.maxWidth = width + 'px';
            }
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

    /** 本地图片加载完成后重刷预览（源码不变，Vditor 会走 transform 再渲染） */
    JmarkEditor.prototype.renderPreview = function () {
        if (!this.vditor) return;
        try { this.vditor.renderPreview(); } catch (e) { /* ignore */ }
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
    /**
     * 深色模式只让大纲与状态栏变深，标题栏 / 菜单 / 工具栏 / 正文一律浅色。
     *
     * Vditor 自己的 `dark` 主题会把工具栏、正文、面板全刷成深色（并挂上
     * .vditor--dark），与上述需求冲突，所以这里**始终**用 classic。
     * 大纲的深色是在 CSS 里通过 --sidebar-* 单独覆盖的，不依赖 Vditor 主题。
     *
     * 参数 dark 仍然保留：正文主题（contentTheme）的自动切换逻辑要用到它，
     * 便于将来若要恢复「整窗深色」时直接改这一处。
     */
    JmarkEditor.prototype.setTheme = function (dark) {
        this.themeDark = !!dark;
        if (!this.vditor) return;
        try {
            this.vditor.setTheme(
                'classic',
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
    /**
     * 工具栏最左侧的大纲开关：负责「贴左布局」与「选中态」两件事。
     *
     * Vditor 的自定义 toolbar 项只接受 name / icon / click，加不了自定义 class，
     * 所以挂载后从这里给 DOM 补类名：
     *   - 父级 .vditor-toolbar__item 加 .tb-left → CSS 用 sticky 吸附在工具栏左侧
     *   - 按钮本身按状态加 / 去 .jmark-on
     *
     * 按钮本身已经排在 toolbar 数组第一位，DOM 顺序天然在最前；
     * 这里补类名只是为了保证「横向滚动时仍贴住左边缘」。
     *
     * 切模式会重建实例，所以每次 _afterReady 都要重新调用。
     */
    JmarkEditor.prototype.syncOutlineButton = function () {
        if (!this.host) return;
        var btn = this.host.querySelector('button[data-type="jmark-outline-toggle"]');
        if (!btn) return;

        var item = btn.closest('.vditor-toolbar__item');
        if (item) {
            item.classList.add('tb-left');
        }

        btn.classList.toggle('jmark-on', !!this.outlineEnabled);
        btn.setAttribute('aria-pressed', this.outlineEnabled ? 'true' : 'false');
    };

    JmarkEditor.prototype.setOutline = function (enabled) {
        this.outlineEnabled = !!enabled;
        if (!this.vditor) return;
        try {
            this.vditor.vditor.outline.toggle(this.vditor.vditor, this.outlineEnabled);
        } catch (e) {
            console.warn('[editor] outline toggle failed', e);
        }
        this.applyOutlineWidth();
        this.syncOutlineButton();
    };

    JmarkEditor.prototype.toggleOutline = function () {
        this.setOutline(!this.outlineEnabled);
        return this.outlineEnabled;
    };

    JmarkEditor.prototype.setTypewriter = function (enabled) {
        this.typewriter = !!enabled;
        if (!this.vditor || !this.vditor.vditor) return;
        var v = this.vditor.vditor;
        try {
            v.options.typewriterMode = this.typewriter;
        } catch (e) { /* ignore */ }

        // 打字机模式只保留“光标居中”的滚动行为，不再写入尾部占位：
        // SV 的 padding-bottom / IR 的 --editor-bottom 都会造成滚到底后还能
        // 继续滚出一段白。app.css 已用 !important 压掉这些占位，这里清掉旧值。
        if (v[v.currentMode] && v[v.currentMode].element) {
            v[v.currentMode].element.style.removeProperty('--editor-bottom');
        }
        if (v.sv && v.sv.element) v.sv.element.style.paddingBottom = '';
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
