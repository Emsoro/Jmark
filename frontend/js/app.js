/**
 * Jmark 应用层：把 Vditor、原生桥、持久化与 UI 装配起来。
 *
 * 文档状态只在这里维护：
 *   doc = { path, name, content, eol, bom, mtime, dirty }
 * 前端是唯一真值来源，磁盘写入由原生桥完成。
 */
(function () {
    'use strict';

    var $ = function (sel) { return document.querySelector(sel); };
    var $$ = function (sel) { return Array.prototype.slice.call(document.querySelectorAll(sel)); };

    var state = {
        // 先用默认值占位；boot() 里 await Store.load() 之后覆盖为磁盘上的真实配置
        settings: Store.getSettings(),
        doc: {
            path: '',
            name: '',
            eol: 'lf',
            bom: false,
            mtime: 0,
            dirty: false
        },
        appInfo: { version: '1.0.2', vditor: '4.0.1' },
        ready: false,
        lastSavedContent: '',
        find: { marks: [], index: -1 },
        dirtyCheckTimer: 0,
        autosaveTimer: 0,
        // 程序化写入内容（打开文件、切换模式、恢复草稿）期间抑制脏标记，
        // 否则 Vditor 初始化/重渲染触发的 input 回调会把干净文档误标为“未保存”
        applying: false
    };

    var editor = new window.JmarkEditor();
    var elToast, elFileName, elDirtyDot;

    // =====================================================================
    // 工具
    // =====================================================================
    function toast(message, kind) {
        if (!elToast) return;
        elToast.textContent = message;
        elToast.className = 'show' + (kind === 'err' ? ' err' : '');
        clearTimeout(elToast._timer);
        elToast._timer = setTimeout(function () {
            elToast.className = kind === 'err' ? 'err' : '';
        }, kind === 'err' ? 3600 : 2200);
    }

    function baseName(path) {
        if (!path) return '';
        var parts = String(path).split(/[\\/]/);
        return parts[parts.length - 1] || path;
    }

    function stripMdExt(name) {
        return String(name || '').replace(/\.(md|markdown|mdown|mkd|mdx|txt)$/i, '');
    }

    function defaultDocName() {
        return '未命名.md';
    }

    function escapeHtml(s) {
        return String(s == null ? '' : s)
            .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
            .replace(/"/g, '&quot;');
    }

    // =====================================================================
    // 文档标题与未保存标记
    // =====================================================================
    function displayName() {
        if (state.doc.path) return state.doc.name || baseName(state.doc.path);
        return state.doc.name || defaultDocName();
    }

    function refreshTitle() {
        var name = displayName();
        var dirty = state.doc.dirty;

        elFileName.querySelector('.fname').textContent = name;
        elFileName.title = state.doc.path || '尚未保存到文件';
        elFileName.classList.toggle('dirty', dirty);

        var title = (dirty ? '• ' : '') + name + ' — Jmark';
        Bridge.invoke('set_title', { title: title });
        Bridge.invoke('set_dirty', { dirty: dirty });

        var st = $('#stSave');
        st.textContent = dirty ? '未保存' : (state.doc.path ? '已保存' : '草稿');
        st.className = 'st-item ' + (dirty ? 'dirty' : 'saved');
        st.title = state.doc.path || '尚未保存到文件';

        $('#stEol').textContent = state.doc.eol === 'crlf' ? 'CRLF' : 'LF';
        $('#stEncoding').textContent = state.doc.bom ? 'UTF-8 BOM' : 'UTF-8';
    }

    function markDirty() {
        if (state.applying) return;
        if (state.doc.dirty) return;
        state.doc.dirty = true;
        refreshTitle();
        scheduleDraft();
    }

    /** 在抑制脏标记的窗口内执行一段程序化内容变更 */
    function withApplying(fn) {
        var prev = state.applying;
        state.applying = true;
        var result;
        try {
            result = fn();
        } finally {
            // Vditor 的 input 回调经由 DOM 事件异步触发，稍后再解除抑制
            setTimeout(function () { state.applying = prev; }, 300);
        }
        return result;
    }

    function setClean(mtime) {
        state.doc.dirty = false;
        if (mtime) state.doc.mtime = mtime;
        state.lastSavedContent = editor.getValue();
        refreshTitle();
        clearDraftSoon();
    }

    // =====================================================================
    // 相对路径图片：按文档所在目录读取并转成内嵌 data: URL
    // =====================================================================
    var localImageTimer = 0;
    var localImageToken = 0;

    function refreshLocalImages(markdown, path) {
        if (!window.JmarkLocalImages) return;
        var token = ++localImageToken;
        if (!path) {
            window.JmarkLocalImages.clear();
            return;
        }
        window.JmarkLocalImages.prepare(markdown || '', path).then(function (loaded) {
            if (token !== localImageToken || !loaded) return;
            window.JmarkLocalImages.refreshStyle();
            editor.renderPreview();
        });
    }

    // 输入过程中延迟扫描，用户新写出的相对图片路径也能显示
    function scheduleLocalImageScan() {
        if (!state.doc.path) return;
        clearTimeout(localImageTimer);
        localImageTimer = setTimeout(function () {
            refreshLocalImages(editor.getValue(), state.doc.path);
        }, 700);
    }

    // =====================================================================
    // 草稿与自动保存
    // =====================================================================
    function scheduleDraft() {
        if (!state.settings.autoSave) return;
        clearTimeout(state.autosaveTimer);
        state.autosaveTimer = setTimeout(saveDraftNow, 900);
    }

    function saveDraftNow() {
        if (!state.ready) return;
        Store.saveDraft({
            path: state.doc.path,
            name: displayName(),
            content: editor.getValue(),
            eol: state.doc.eol,
            bom: state.doc.bom,
            dirty: state.doc.dirty,
            mtime: state.doc.mtime
        });
    }

    function clearDraftSoon() {
        // 保存成功后清掉草稿，避免下次启动把旧内容当成未保存修改
        clearTimeout(state.autosaveTimer);
        if (!state.doc.dirty) Store.clearDraft();
    }

    // =====================================================================
    // 外部修改检测
    // =====================================================================
    function startDirtyWatch() {
        clearInterval(state.dirtyCheckTimer);
        state.dirtyCheckTimer = setInterval(checkExternalChange, 2500);
    }

    async function checkExternalChange() {
        if (!state.doc.path || state.doc.dirty) return;
        var res = await Bridge.invoke('file_stat', { path: state.doc.path });
        if (!res || !res.ok) return;
        if (state.doc.mtime && res.mtime && res.mtime !== state.doc.mtime) {
            state.doc.mtime = res.mtime;
            var reload = await askConfirm(
                '文件已被修改',
                '「' + displayName() + '」已在其他程序中修改。\n\n是否重新载入磁盘上的最新内容？\n（选择“保留”将维持当前编辑内容）',
                { okText: '重新载入', cancelText: '保留' }
            );
            if (reload) await openPath(state.doc.path, { silent: false, force: true });
        }
    }

    // =====================================================================
    // 文件操作
    // =====================================================================
    function applyDoc(payload) {
        state.doc.path = payload.path || '';
        state.doc.name = payload.name || baseName(payload.path) || defaultDocName();
        state.doc.eol = payload.eol === 'crlf' ? 'crlf' : 'lf';
        state.doc.bom = !!payload.bom;
        state.doc.mtime = payload.mtime || 0;

        showWelcome(false);
        withApplying(function () { editor.setValue(payload.content || '', true); });
        refreshLocalImages(payload.content || '', state.doc.path);
        state.doc.dirty = false;
        state.lastSavedContent = payload.content || '';
        refreshTitle();
        updateCounts();
        Store.clearDraft();
        if (state.doc.path) {
            Store.pushRecent(state.doc.path, state.doc.name);
            renderRecent();
        }
    }

    async function newFile(options) {
        options = options || {};
        if (!options.force && !(await confirmDiscard())) return false;

        state.doc.path = '';
        state.doc.name = defaultDocName();
        state.doc.eol = 'lf';
        state.doc.bom = false;
        state.doc.mtime = 0;
        showWelcome(false);
        withApplying(function () { editor.setValue('', true); });
        refreshLocalImages('', '');
        state.doc.dirty = false;
        state.lastSavedContent = '';
        refreshTitle();
        updateCounts();
        Store.clearDraft();
        editor.focus();
        return true;
    }

    function confirmDiscard() {
        if (!state.doc.dirty) return Promise.resolve(true);
        return askConfirm(
            '放弃修改',
            '「' + displayName() + '」有未保存的修改。\n\n确定要丢弃这些修改吗？',
            { okText: '丢弃修改', cancelText: '保留', danger: true }
        );
    }

    async function openFile() {
        if (!(await confirmDiscard())) return;
        var res = await Bridge.invoke('open_file', {});
        if (!res || !res.ok) {
            if (res && res.reason === 'read_failed') toast('读取失败：' + (res.path || ''), 'err');
            return;
        }
        applyDoc(res);
        toast('已打开 ' + res.name);
    }

    async function openDemo() {
        if (!(await confirmDiscard())) return;
        var demo = window.JmarkDemo || { content: '# Jmark\n', name: '示例.md' };
        applyDoc({
            path: '',
            name: demo.name,
            content: demo.content,
            eol: 'lf',
            bom: false,
            mtime: 0
        });
        state.doc.dirty = false;
        refreshTitle();
        editor.focus();
    }

    async function openPath(path, options) {
        options = options || {};
        if (!options.force && !(await confirmDiscard())) return;

        var res = await Bridge.invoke('open_path', { path: path });
        if (!res || !res.ok) {
            var reason = res && res.reason;
            if (reason === 'read_failed') toast('读取失败：' + path, 'err');
            else if (reason === 'missing') toast('文件不存在：' + path, 'err');
            else toast('无法打开：' + path, 'err');
            if (reason === 'read_failed' || reason === 'missing') {
                Store.removeRecent(path);
                renderRecent();
            }
            return;
        }
        applyDoc(res);
        if (!options.silent) toast('已打开 ' + res.name);
    }

    async function saveFile() {
        if (!state.doc.path) return saveFileAs();
        return writeTo(state.doc.path, { keepName: true });
    }

    async function saveFileAs() {
        var dir = state.doc.path ? state.doc.path.replace(/[\\/][^\\/]*$/, '') : '';
        var res = await Bridge.invoke('save_file_as', {
            content: editor.getValue(),
            default_name: displayName(),
            default_dir: dir,
            eol: state.doc.eol,
            bom: state.doc.bom
        });
        if (!res || !res.ok) {
            if (res && res.reason === 'write_failed') toast('写入失败：' + (res.path || ''), 'err');
            return false;
        }
        state.doc.path = res.path;
        state.doc.name = res.name || baseName(res.path);
        setClean(res.mtime || 0);
        Store.pushRecent(state.doc.path, state.doc.name);
        renderRecent();
        toast('已保存 ' + state.doc.name);
        return true;
    }

    async function writeTo(path, options) {
        options = options || {};
        var res = await Bridge.invoke('save_file', {
            path: path,
            content: editor.getValue(),
            eol: state.doc.eol,
            bom: state.doc.bom
        });
        if (!res || !res.ok) {
            toast('写入失败：' + path, 'err');
            return false;
        }
        if (!options.keepName) {
            state.doc.path = path;
            state.doc.name = baseName(path);
        }
        setClean(res.mtime || 0);
        toast('已保存 ' + displayName());
        return true;
    }

    async function reloadFromDisk() {
        if (!state.doc.path) {
            toast('当前文档还没有对应的文件');
            return;
        }
        if (state.doc.dirty) {
            var reloadOk = await askConfirm(
                '重新载入',
                '重新载入会丢弃当前未保存的修改，继续吗？',
                { okText: '重新载入', cancelText: '取消', danger: true }
            );
            if (!reloadOk) return;
        }
        await openPath(state.doc.path, { silent: false, force: true });
    }

    // =====================================================================
    // 导出
    // =====================================================================
    function currentHtmlForExport() {
        var markdown = editor.getValue();
        var html = window.Exporter.mdToHtml(editor.getVditorInstance(), markdown);
        return window.JmarkLocalImages
            ? window.JmarkLocalImages.transform(html)
            : html;
    }

    async function exportHtml() {
        var base = stripMdExt(displayName()) || '未命名';
        var html = currentHtmlForExport();
        var docHtml = window.Exporter.buildHtmlDocument(base, html, {
            dark: effectiveDark(),
            maxWidth: state.settings.contentWidth,
            sourcePath: state.doc.path
        });
        var res = await Bridge.invoke('save_export', {
            title: '导出 HTML',
            default_name: base + '.html',
            default_dir: state.doc.path ? state.doc.path.replace(/[\\/][^\\/]*$/, '') : '',
            filters: [{ name: 'HTML 网页', pattern: '*.html' }, { name: '所有文件', pattern: '*.*' }],
            content: docHtml
        });
        if (res && res.ok) toast('已导出 ' + res.name);
        else if (res && res.reason === 'write_failed') toast('导出失败', 'err');
    }

    async function exportMarkdown() {
        var base = stripMdExt(displayName()) || '未命名';
        var res = await Bridge.invoke('save_export', {
            title: '导出 Markdown 副本',
            default_name: base + '.md',
            default_dir: state.doc.path ? state.doc.path.replace(/[\\/][^\\/]*$/, '') : '',
            filters: [{ name: 'Markdown 文档', pattern: '*.md' }, { name: '所有文件', pattern: '*.*' }],
            content: editor.getValue()
        });
        if (res && res.ok) toast('已导出 ' + res.name);
        else if (res && res.reason === 'write_failed') toast('导出失败', 'err');
    }

    async function exportText() {
        var base = stripMdExt(displayName()) || '未命名';
        var res = await Bridge.invoke('save_export', {
            title: '导出纯文本',
            default_name: base + '.txt',
            default_dir: state.doc.path ? state.doc.path.replace(/[\\/][^\\/]*$/, '') : '',
            filters: [{ name: '纯文本', pattern: '*.txt' }, { name: '所有文件', pattern: '*.*' }],
            content: window.Exporter.mdToPlainText(editor.getValue())
        });
        if (res && res.ok) toast('已导出 ' + res.name);
        else if (res && res.reason === 'write_failed') toast('导出失败', 'err');
    }

    function printDocument() {
        window.Exporter.printDocument(stripMdExt(displayName()) || '未命名', currentHtmlForExport());
    }

    // =====================================================================
    // 图片插入（本地文件 → data URL）
    // =====================================================================
    function insertDataUrlImage(name, mime, base64) {
        var alt = stripMdExt(name || 'image');
        var md = '![' + alt + '](data:' + mime + ';base64,' + base64 + ')';
        editor.insertMD(md);
        markDirty();
        toast('已插入 ' + (name || '图片'));
    }

    async function insertImage() {
        var res = await Bridge.invoke('pick_image', {});
        if (!res || !res.ok) {
            if (res && res.reason === 'unsupported_in_browser') {
                toast('浏览器预览模式不支持选择本地图片', 'err');
            } else if (res && res.reason === 'too_large') {
                toast('图片超过 24MB，无法内嵌', 'err');
            } else if (res && res.reason === 'read_failed') {
                toast('图片读取失败', 'err');
            }
            return;
        }
        insertDataUrlImage(res.name, res.mime, res.base64);
    }

    async function handleImageFiles(files) {
        var list = Array.prototype.slice.call(files || []);
        if (!list.length) return;
        for (var i = 0; i < list.length; i++) {
            var file = list[i];
            var path = file.jmarkPath || '';
            var base64 = '';
            var mime = file.type || '';
            var name = file.name || 'image';

            if (path) {
                var res = await Bridge.invoke('read_image', { path: path });
                if (res && res.ok) {
                    base64 = res.base64;
                    mime = res.mime;
                    name = res.name || name;
                }
            }
            if (!base64) {
                base64 = await readFileAsBase64(file);
            }
            if (!base64) {
                toast('无法读取图片：' + name, 'err');
                continue;
            }
            insertDataUrlImage(name, mime || 'image/png', base64);
        }
    }

    function readFileAsBase64(file) {
        return new Promise(function (resolve) {
            try {
                var reader = new FileReader();
                reader.onload = function () {
                    var result = String(reader.result || '');
                    var comma = result.indexOf(',');
                    resolve(comma >= 0 ? result.slice(comma + 1) : '');
                };
                reader.onerror = function () { resolve(''); };
                reader.readAsDataURL(file);
            } catch (e) {
                resolve('');
            }
        });
    }

    // =====================================================================
    // 主题
    // =====================================================================
    function systemPrefersDark() {
        return !!(window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches);
    }

    // 四套配色（与 css/themes.css 的 body[data-theme=...] 一一对应）
    var PALETTES = [
        { id: 'bloom', name: '晨樱' },
        { id: 'lilac', name: '薰衣草' },
        { id: 'mocha', name: '奶咖' },
        { id: 'neon', name: '霓虹蓝' }
    ];

    function paletteName(id) {
        for (var i = 0; i < PALETTES.length; i += 1) {
            if (PALETTES[i].id === id) return PALETTES[i].name;
        }
        return PALETTES[0].name;
    }

    function effectivePalette() {
        var id = state.settings.palette;
        for (var i = 0; i < PALETTES.length; i += 1) {
            if (PALETTES[i].id === id) return id;
        }
        return PALETTES[0].id;
    }

    function effectiveDark() {
        var a = state.settings.appearance;
        if (a === 'dark') return true;
        if (a === 'light') return false;
        return systemPrefersDark();
    }

    function applyTheme() {
        var dark = effectiveDark();
        // 两个正交维度：色板负责主色与表面色，appearance 负责明暗
        document.body.dataset.theme = effectivePalette();
        document.body.dataset.appearance = dark ? 'dark' : 'light';
        editor.setTheme(dark);
        // 不再因「深色」强制切换正文内容主题。
        // 深色现在只作用于大纲与状态栏，正文纸张始终是浅色，
        // 若把 contentTheme 切成 dark 反而会让正文变成深底浅字。
        // 正文配色完全由用户在设置里选择。
        if (state.settings.contentTheme !== editor.contentTheme) {
            editor.setContentTheme(state.settings.contentTheme);
        }
    }

    /** 循环切换配色（视图菜单 / Ctrl+Shift+P） */
    function cyclePalette() {
        var ids = PALETTES.map(function (p) { return p.id; });
        var idx = ids.indexOf(effectivePalette());
        var next = ids[(idx + 1) % ids.length];
        state.settings = Store.patchSettings({ palette: next });
        applyTheme();
        syncSettingsUi();
        syncMenuChecks();
        toast('配色：' + paletteName(next));
    }

    /** 指定配色（视图菜单里的四套色板） */
    function setPalette(id) {
        if (effectivePalette() === id) return;
        state.settings = Store.patchSettings({ palette: id });
        applyTheme();
        syncSettingsUi();
        syncMenuChecks();
        toast('配色：' + paletteName(id));
    }

    function toggleTheme() {
        var dark = effectiveDark();
        state.settings = Store.patchSettings({ appearance: dark ? 'light' : 'dark' });
        applyTheme();
        syncSettingsUi();
        syncMenuChecks();
        toast(dark ? '浅色' : '深色');
    }

    /** 专注模式开关：键盘 F11 与菜单项共用，保证菜单勾选状态一致 */
    function toggleFocusMode() {
        var on = document.body.classList.toggle('focus-mode');
        syncMenuChecks();
        toast(on ? '专注模式：开' : '专注模式：关');
    }

    // =====================================================================
    // 字号 / 宽度 / 缩放
    // =====================================================================
    function applyTypography() {
        editor.fontSize = state.settings.fontSize;
        editor.contentWidth = state.settings.contentWidth;
        editor.applyTypography();
        $('#setFontSizeVal').textContent = state.settings.fontSize + 'px';
        $('#setWidthVal').textContent = state.settings.contentWidth + 'px';
    }

    function setFontSize(px) {
        var v = Math.max(12, Math.min(24, Math.round(px)));
        state.settings = Store.patchSettings({ fontSize: v });
        applyTypography();
        syncSettingsUi();
    }

    function setContentWidth(px) {
        var v = Math.max(600, Math.min(1400, Math.round(px / 20) * 20));
        state.settings = Store.patchSettings({ contentWidth: v });
        applyTypography();
        syncSettingsUi();
    }

    // =====================================================================
    // 状态栏统计
    // =====================================================================
    function updateCounts() {
        var text = editor.getValue() || '';
        var chars = text.replace(/\s/g, '').length;
        var lines = text ? text.split('\n').length : 0;
        var words = (text.match(/[\u4e00-\u9fa5]/g) || []).length +
            (text.replace(/[\u4e00-\u9fa5]/g, ' ').match(/[A-Za-z0-9_'’-]+/g) || []).length;
        $('#stCount').textContent = chars + ' 字 · ' + words + ' 词 · ' + lines + ' 行';
        updateCursor();
    }

    function updateCursor() {
        var pos = editor.getCursorLineCol();
        $('#stCursor').textContent = '行 ' + pos.line + ', 列 ' + pos.col;
    }

    function updateModeLabel() {
        var labels = window.JmarkEditor.MODE_LABEL || {};
        $('#stMode').textContent = labels[editor.mode] || editor.mode;
    }

    // =====================================================================
    // 欢迎页与最近文件
    // =====================================================================
    function showWelcome(show) {
        $('#welcome').classList.toggle('hidden', !show);
        $('#editorHost').classList.toggle('hidden', !!show);
    }

    function renderRecent() {
        var list = Store.getRecent();
        var pop = $('#recentMenu');
        pop.innerHTML = '';

        if (!list.length) {
            var empty = document.createElement('button');
            empty.className = 'disabled';
            empty.textContent = '暂无最近文件';
            pop.appendChild(empty);
        } else {
            list.forEach(function (item) {
                var btn = document.createElement('button');
                btn.innerHTML = '<span>' + escapeHtml(item.name || baseName(item.path)) + '</span>' +
                    '<span class="sub">' + escapeHtml(item.path) + '</span>';
                btn.title = item.path;
                btn.addEventListener('click', function () {
                    closeMenus();
                    openPath(item.path);
                });
                pop.appendChild(btn);
            });
            var sep = document.createElement('div');
            sep.className = 'menu-sep';
            pop.appendChild(sep);
            var clear = document.createElement('button');
            clear.textContent = '清除最近记录';
            clear.addEventListener('click', function () {
                closeMenus();
                Store.clearRecent();
                renderRecent();
                toast('已清除最近文件');
            });
            pop.appendChild(clear);
        }

        // 欢迎页也展示最近文件
        var wr = $('#welcomeRecent');
        wr.innerHTML = '';
        if (list.length) {
            var title = document.createElement('div');
            title.className = 'wr-title';
            title.textContent = '最近打开';
            wr.appendChild(title);
            list.slice(0, 6).forEach(function (item) {
                var row = document.createElement('div');
                row.className = 'wr-item';
                row.innerHTML = '<span class="nm">' + escapeHtml(item.name || baseName(item.path)) + '</span>' +
                    '<span class="pth">' + escapeHtml(item.path) + '</span>';
                row.title = item.path;
                row.addEventListener('click', function () { openPath(item.path); });
                wr.appendChild(row);
            });
        }
    }

    // =====================================================================
    // 菜单
    // =====================================================================
    function closeMenus() {
        $$('.menu.open').forEach(function (m) { m.classList.remove('open'); });
    }

    function setupMenus() {
        $$('.menu > .menu-btn').forEach(function (btn) {
            btn.addEventListener('click', function (e) {
                e.stopPropagation();
                var menu = btn.parentElement;
                var wasOpen = menu.classList.contains('open');
                closeMenus();
                if (!wasOpen) {
                    menu.classList.add('open');
                    syncMenuChecks();   // 每次打开都按当前状态刷新勾选
                }
            });
            btn.addEventListener('mouseenter', function () {
                if ($('.menu.open')) {
                    closeMenus();
                    btn.parentElement.classList.add('open');
                    syncMenuChecks();
                }
            });
        });

        document.addEventListener('click', function (e) {
            if (!e.target.closest('.menu')) closeMenus();
        });

        $$('.menu-pop button[data-act]').forEach(function (btn) {
            btn.addEventListener('click', function () {
                closeMenus();
                runAction(btn.dataset.act);
            });
        });

        // 欢迎页与标题栏里的操作按钮复用同一套动作
        $$('[data-act]').forEach(function (btn) {
            if (btn.closest('.menu-pop')) return;
            btn.addEventListener('click', function () {
                closeMenus();
                runAction(btn.dataset.act);
            });
        });
    }

    function runAction(act) {
        switch (act) {
            case 'new': newFile(); break;
            case 'demo': openDemo(); break;
            case 'open': openFile(); break;
            case 'save': saveFile(); break;
            case 'saveAs': saveFileAs(); break;
            case 'reload': reloadFromDisk(); break;
            case 'reveal':
                if (!state.doc.path) toast('当前文档还没有对应的文件');
                else Bridge.invoke('reveal_in_explorer', { path: state.doc.path });
                break;
            case 'exportHtml': exportHtml(); break;
            case 'exportMd': exportMarkdown(); break;
            case 'exportTxt': exportText(); break;
            case 'print': printDocument(); break;
            case 'quit': requestQuit(); break;
            case 'mode-ir': switchMode('ir'); break;
            case 'mode-wysiwyg': switchMode('wysiwyg'); break;
            case 'mode-sv': switchMode('sv'); break;
            case 'toggleOutline': toggleOutline(); break;
            case 'toggleTypewriter': toggleTypewriter(); break;
            case 'toggleFocus': toggleFocusMode(); break;
            case 'zoomIn': setFontSize(state.settings.fontSize + 1); break;
            case 'zoomOut': setFontSize(state.settings.fontSize - 1); break;
            case 'zoomReset': setFontSize(15); break;
            case 'theme-toggle': toggleTheme(); break;
            case 'palette-bloom': setPalette('bloom'); break;
            case 'palette-lilac': setPalette('lilac'); break;
            case 'palette-mocha': setPalette('mocha'); break;
            case 'palette-neon': setPalette('neon'); break;
            case 'settings': togglePanel('#settingsPanel'); break;
            case 'shortcuts': showShortcuts(); break;
            case 'markdownHelp': showMarkdownHelp(); break;
            case 'about': showAbout(); break;
            default: break;
        }
    }

    function switchMode(mode) {
        if (editor.mode === mode) return;
        editor.setMode(mode);
        state.settings = Store.patchSettings({ mode: mode });
        updateModeLabel();
        syncSettingsUi();
        syncMenuChecks();
        toast('模式：' + (window.JmarkEditor.MODE_LABEL[mode] || mode));
    }

    function toggleOutline() {
        var on = editor.toggleOutline();
        state.settings = Store.patchSettings({ outline: on });
        syncSettingsUi();
        syncMenuChecks();
    }

    function toggleTypewriter() {
        editor.setTypewriter(!editor.typewriter);
        state.settings = Store.patchSettings({ typewriter: editor.typewriter });
        syncMenuChecks();
        toast(editor.typewriter ? '打字机模式：开' : '打字机模式：关');
    }

    async function requestQuit() {
        // 退出场景单独给出更贴切的标题与按钮文案，
        // 不走 confirmDiscard() 的通用「放弃修改」措辞
        if (state.doc.dirty) {
            var ok = await askConfirm(
                '退出 Jmark',
                '「' + displayName() + '」有未保存的修改。\n\n确定要退出并丢弃这些修改吗？',
                { okText: '退出', cancelText: '返回', danger: true }
            );
            if (!ok) return;
        }
        Bridge.invoke('set_dirty', { dirty: false });
        Bridge.invoke('window_close', {});
    }

    // =====================================================================
    // 面板（查找替换 / 设置 / 信息）
    // =====================================================================
    function togglePanel(selector) {
        var panel = $(selector);
        var willShow = panel.classList.contains('hidden');
        $$('.panel').forEach(function (p) { p.classList.add('hidden'); });
        if (willShow) {
            panel.classList.remove('hidden');
            if (selector === '#findPanel') {
                $('#fpFind').focus();
                $('#fpFind').select();
            }
        }
    }

    function closePanels() {
        $$('.panel').forEach(function (p) { p.classList.add('hidden'); });
    }

    // ---------------------------------------------------------------------
    // 菜单选中状态
    //
    // data-radio="mode"  ：同组互斥，当前编辑模式高亮
    // data-check="xxx"   ：独立开关项，按状态打勾
    // ---------------------------------------------------------------------
    function syncMenuChecks() {
        // 互斥组：编辑模式
        var modeActs = { ir: 'mode-ir', wysiwyg: 'mode-wysiwyg', sv: 'mode-sv' };
        var currentModeAct = modeActs[editor.mode] || 'mode-ir';
        $$('.menu-pop button[data-radio="mode"]').forEach(function (btn) {
            btn.classList.toggle('checked', btn.dataset.act === currentModeAct);
            btn.setAttribute('aria-checked', btn.dataset.act === currentModeAct ? 'true' : 'false');
        });

        // 互斥组：配色
        var currentPaletteAct = 'palette-' + effectivePalette();
        $$('.menu-pop button[data-radio="palette"]').forEach(function (btn) {
            btn.classList.toggle('checked', btn.dataset.act === currentPaletteAct);
            btn.setAttribute('aria-checked', btn.dataset.act === currentPaletteAct ? 'true' : 'false');
        });

        // 开关项
        var checks = {
            outline: !!editor.outlineEnabled,
            typewriter: !!editor.typewriter,
            focus: document.body.classList.contains('focus-mode'),
            dark: effectiveDark()
        };
        $$('.menu-pop button[data-check]').forEach(function (btn) {
            var on = !!checks[btn.dataset.check];
            btn.classList.toggle('checked', on);
            btn.setAttribute('aria-checked', on ? 'true' : 'false');
        });
    }

    function syncSettingsUi() {
        $('#setPalette').value = effectivePalette();
        $('#setAppearance').value = state.settings.appearance;
        $('#setContentTheme').value = state.settings.contentTheme;
        $('#setCodeTheme').value = state.settings.codeTheme;
        $('#setMode').value = state.settings.mode;
        $('#setFontSize').value = state.settings.fontSize;
        $('#setWidth').value = state.settings.contentWidth;
        $('#setAutoSave').checked = !!state.settings.autoSave;
        $('#setFontSizeVal').textContent = state.settings.fontSize + 'px';
        $('#setWidthVal').textContent = state.settings.contentWidth + 'px';
    }

    function setupPanels() {
        $('#settingsClose').addEventListener('click', closePanels);
        $('#infoClose').addEventListener('click', closePanels);
        $('#fpClose').addEventListener('click', closePanels);

        $('#setPalette').addEventListener('change', function (e) {
            state.settings = Store.patchSettings({ palette: e.target.value });
            applyTheme();
            syncMenuChecks();
            toast('配色：' + paletteName(e.target.value));
        });
        $('#setAppearance').addEventListener('change', function (e) {
            state.settings = Store.patchSettings({ appearance: e.target.value });
            applyTheme();
            syncMenuChecks();
        });
        $('#setContentTheme').addEventListener('change', function (e) {
            state.settings = Store.patchSettings({ contentTheme: e.target.value });
            editor.setContentTheme(e.target.value);
        });
        $('#setCodeTheme').addEventListener('change', function (e) {
            state.settings = Store.patchSettings({ codeTheme: e.target.value });
            editor.setCodeTheme(e.target.value);
        });
        $('#setMode').addEventListener('change', function (e) {
            switchMode(e.target.value);
        });
        $('#setFontSize').addEventListener('input', function (e) {
            setFontSize(Number(e.target.value));
        });
        $('#setWidth').addEventListener('input', function (e) {
            setContentWidth(Number(e.target.value));
        });
        $('#setAutoSave').addEventListener('change', function (e) {
            state.settings = Store.patchSettings({ autoSave: e.target.checked });
            if (e.target.checked) scheduleDraft();
        });

        $('#btnResetSettings').addEventListener('click', async function () {
            var resetOk = await askConfirm(
                '恢复默认设置',
                '确定要把所有设置恢复为默认值吗？\n（最近文档与草稿不受影响）',
                { okText: '恢复默认', cancelText: '取消' }
            );
            if (!resetOk) return;
            state.settings = Store.patchSettings(Store.DEFAULT_SETTINGS);
            applyTheme();
            applyTypography();
            editor.setContentTheme(state.settings.contentTheme);
            editor.setCodeTheme(state.settings.codeTheme);
            editor.setTypewriter(!!state.settings.typewriter);
            if (editor.mode !== state.settings.mode) editor.setMode(state.settings.mode);
            syncSettingsUi();
            syncMenuChecks();
            updateModeLabel();
            toast('已恢复默认设置');
        });

        // 查找替换
        $('#fpFind').addEventListener('input', runFind);
        $('#fpFind').addEventListener('keydown', function (e) {
            if (e.key === 'Enter') {
                e.preventDefault();
                e.shiftKey ? findPrev() : findNext();
            } else if (e.key === 'Escape') {
                closePanels();
            }
        });
        $('#fpNext').addEventListener('click', findNext);
        $('#fpPrev').addEventListener('click', findPrev);
        $('#fpReplaceOne').addEventListener('click', replaceOne);
        $('#fpReplaceAll').addEventListener('click', replaceAll);
        $('#fpCase').addEventListener('change', runFind);
        $('#fpWhole').addEventListener('change', runFind);
    }

    function findOpts() {
        return {
            caseSensitive: $('#fpCase').checked,
            wholeWord: $('#fpWhole').checked
        };
    }

    function runFind() {
        var needle = $('#fpFind').value;
        if (!needle) {
            state.find = { marks: [], index: -1 };
            $('#fpCount').textContent = '0/0';
            return;
        }
        var res = editor.find(needle, findOpts());
        state.find = { marks: res.marks, index: res.total ? 0 : -1 };
        updateFindCount();
        if (res.total) editor.scrollToText(needle, findOpts());
    }

    function updateFindCount() {
        var total = state.find.marks.length;
        var idx = state.find.index >= 0 ? state.find.index + 1 : 0;
        $('#fpCount').textContent = idx + '/' + total;
    }

    function findNext() {
        if (!state.find.marks.length) return runFind();
        state.find.index = (state.find.index + 1) % state.find.marks.length;
        updateFindCount();
        editor.scrollToText($('#fpFind').value, findOpts());
    }

    function findPrev() {
        if (!state.find.marks.length) return runFind();
        state.find.index = (state.find.index - 1 + state.find.marks.length) % state.find.marks.length;
        updateFindCount();
        editor.scrollToText($('#fpFind').value, findOpts());
    }

    function replaceOne() {
        var needle = $('#fpFind').value;
        if (!needle) return;
        var res = editor.replaceOne(needle, $('#fpReplace').value, findOpts());
        if (res.ok) {
            markDirty();
            runFind();
        } else {
            toast('没有可替换的匹配项');
        }
    }

    function replaceAll() {
        var needle = $('#fpFind').value;
        if (!needle) return;
        var res = editor.replaceAll(needle, $('#fpReplace').value, findOpts());
        if (res.ok) {
            if (res.count) {
                markDirty();
                toast('已替换 ' + res.count + ' 处');
            } else {
                toast('没有匹配项');
            }
            runFind();
        }
    }

    // =====================================================================
    // 信息弹层
    // =====================================================================
    function showInfo(title, html) {
        $('#infoTitle').textContent = title;
        $('#infoBody').innerHTML = html;
        $$('.panel').forEach(function (p) { p.classList.add('hidden'); });
        $('#infoPanel').classList.remove('hidden');
    }

    // =====================================================================
    // 确认对话框
    // =====================================================================
    /**
     * 自绘确认框，替代浏览器原生 confirm()。
     *
     * 为什么不用 confirm()：WebView2 弹出的原生对话框标题取自页面域名，
     * 会显示成「tauricpp.app 显示」—— 既不是应用名，也无法通过 JS 修改。
     * 自绘对话框可以完全控制标题、按钮文案与样式，且深浅色模式都跟随主题。
     *
     * @param {string} title 对话框标题
     * @param {string} message 正文（支持 \n 换行）
     * @param {object} [opts] { okText, cancelText, danger }
     * @returns {Promise<boolean>} 点「确定」为 true
     */
    function askConfirm(title, message, opts) {
        opts = opts || {};
        return new Promise(function (resolve) {
            var mask = $('#confirmMask');
            var okBtn = $('#confirmOk');
            var cancelBtn = $('#confirmCancel');
            var body = $('#confirmBody');

            $('#confirmTitle').textContent = title || '提示';
            body.textContent = message || '';
            okBtn.textContent = opts.okText || '确定';
            cancelBtn.textContent = opts.cancelText || '取消';

            // 焦点默认落在「确定」上，回车可直接确认；Esc 视为取消
            function cleanup(result) {
                mask.classList.add('hidden');
                document.removeEventListener('keydown', onKey, true);
                okBtn.removeEventListener('click', onOk);
                cancelBtn.removeEventListener('click', onCancel);
                mask.removeEventListener('mousedown', onMaskDown);
                resolve(result);
            }
            function onOk() { cleanup(true); }
            function onCancel() { cleanup(false); }
            function onKey(e) {
                if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); onCancel(); }
                else if (e.key === 'Enter') { e.preventDefault(); e.stopPropagation(); onOk(); }
            }
            // 点遮罩空白处 = 取消；点对话框内部不触发
            function onMaskDown(e) { if (e.target === mask) onCancel(); }

            okBtn.addEventListener('click', onOk);
            cancelBtn.addEventListener('click', onCancel);
            mask.addEventListener('mousedown', onMaskDown);
            document.addEventListener('keydown', onKey, true);

            mask.classList.remove('hidden');
            okBtn.focus();
        });
    }

    function showShortcuts() {
        var rows = [
            ['新建 / 打开', 'Ctrl+N / Ctrl+O'],
            ['保存 / 另存为', 'Ctrl+S / Ctrl+Shift+S'],
            ['查找 / 替换', 'Ctrl+F / Ctrl+H'],
            ['粗体 / 斜体', 'Ctrl+B / Ctrl+I'],
            ['超链接', 'Ctrl+K'],
            ['行内代码 / 代码块', 'Ctrl+G / Ctrl+U'],
            ['无序 / 有序列表', 'Ctrl+L / Ctrl+O'],
            ['表格', 'Ctrl+M'],
            ['撤销 / 重做', 'Ctrl+Z / Ctrl+Y'],
            ['放大 / 缩小字号', 'Ctrl+= / Ctrl+-'],
            ['重置字号', 'Ctrl+0'],
            ['打字机模式', 'Ctrl+Shift+T'],
            ['专注模式', 'F11'],
            ['设置', 'Ctrl+,'],
            ['打印 / 存为 PDF', 'Ctrl+P'],
            ['开发者工具', 'F12']
        ];
        showInfo('快捷键一览', '<table><tbody>' + rows.map(function (r) {
            return '<tr><td>' + r[0] + '</td><th><code>' + r[1] + '</code></th></tr>';
        }).join('') + '</tbody></table>');
    }

    function showMarkdownHelp() {
        var html = [
            '<h3>基础语法</h3>',
            '<table><tbody>',
            '<tr><td>标题</td><th><code># 一级</code> … <code>###### 六级</code></th></tr>',
            '<tr><td>粗体 / 斜体</td><th><code>**粗体**</code> <code>*斜体*</code></th></tr>',
            '<tr><td>删除线</td><th><code>~~删除~~</code></th></tr>',
            '<tr><td>链接 / 图片</td><th><code>[文字](url)</code> <code>![替代文字](url)</code></th></tr>',
            '<tr><td>引用</td><th><code>&gt; 引用</code></th></tr>',
            '<tr><td>列表</td><th><code>- 项</code> <code>1. 项</code> <code>- [ ] 任务</code></th></tr>',
            '<tr><td>代码</td><th><code>`行内`</code> <code>```js 代码块 ```</code></th></tr>',
            '<tr><td>表格</td><th><code>| a | b |</code> + <code>| --- | --- |</code></th></tr>',
            '<tr><td>公式</td><th><code>$E=mc^2$</code> <code>$$ \\int_0^1 x^2 dx $$</code></th></tr>',
            '</tbody></table>',
            '<h3>Jmark 扩展能力</h3>',
            '<p>内嵌 <strong>Mermaid</strong> 流程图 / 时序图、<strong>ECharts</strong> 图表、<strong>KaTeX</strong> 公式渲染，全部本地离线可用。</p>',
            '<p>用 <code>```mermaid</code> 代码块写图形，用 <code>```echarts</code> 写图表 JSON，即时渲染。</p>'
        ].join('');
        showInfo('Markdown 语法', html);
    }

    function showAbout() {
        var html = [
            '<h3>Jmark ' + escapeHtml(state.appInfo.version) + '</h3>',
            '<p>一个轻量的桌面 Markdown 编辑器。单个程序文件，无需安装、无需联网，'
            + '打开即用；文档始终保存在你选择的 .md 文件里。</p>',
            '<h3>快捷键</h3><p>Ctrl+N 新建 · Ctrl+O 打开 · Ctrl+S 保存 · Ctrl+F 查找 · Ctrl+P 打印</p>',
            '<h3>数据位置</h3><p>设置与草稿保存在本机应用数据目录；文档写回你选择的文件路径，不产生额外的临时文件。</p>'
        ].join('');
        showInfo('关于 Jmark', html);
    }

    // =====================================================================
    // 键盘快捷键
    // =====================================================================
    function setupShortcuts() {
        window.addEventListener('keydown', function (e) {
            var mod = e.ctrlKey || e.metaKey;
            var key = (e.key || '').toLowerCase();

            // F11 专注模式、F12 由原生处理（DevTools）
            if (e.key === 'F11') {
                e.preventDefault();
                toggleFocusMode();
                return;
            }
            if (!mod) {
                if (e.key === 'Escape') {
                    closePanels();
                    closeMenus();
                }
                return;
            }

            switch (key) {
                case 'n': e.preventDefault(); newFile(); break;
                case 'o': e.preventDefault(); e.shiftKey ? saveFileAs() : openFile(); break;
                case 's': e.preventDefault(); e.shiftKey ? saveFileAs() : saveFile(); break;
                case 'f': e.preventDefault(); togglePanel('#findPanel'); break;
                case 'h': e.preventDefault(); togglePanel('#findPanel'); $('#fpReplace').focus(); break;
                case 'p': e.preventDefault(); printDocument(); break;
                case ',': e.preventDefault(); togglePanel('#settingsPanel'); break;
                case '=': case '+': e.preventDefault(); setFontSize(state.settings.fontSize + 1); break;
                case '-': e.preventDefault(); setFontSize(state.settings.fontSize - 1); break;
                case '0': e.preventDefault(); setFontSize(15); break;
                case 't':
                    if (e.shiftKey) { e.preventDefault(); toggleTypewriter(); }
                    break;
                default: break;
            }
        });
    }

    // =====================================================================
    // 拖拽打开文件 / 插入图片
    // =====================================================================
    function setupDragDrop() {
        var hint = $('#dropHint');
        var depth = 0;

        // WebView2 原生拖放：C++ 侧拦截 OLE 拖拽并 Emit file-dropped
        if (window.__tauricpp__ && window.__tauricpp__.listen) {
            window.__tauricpp__.listen('file-dropped', function (payload) {
                hint.classList.add('hidden');
                if (!payload || !payload.path) return;
                var path = payload.path;
                if (/\.(png|jpe?g|gif|webp|bmp|svg|ico|avif)$/i.test(path)) {
                    Bridge.invoke('read_image', { path: path }).then(function (res) {
                        if (res && res.ok) insertDataUrlImage(res.name, res.mime, res.base64);
                        else toast('图片读取失败', 'err');
                    });
                    return;
                }
                openPath(path);
            });
        }

        // 浏览器预览环境：走标准 HTML5 拖放
        window.addEventListener('dragenter', function (e) {
            e.preventDefault();
            depth++;
            hint.classList.remove('hidden');
        });
        window.addEventListener('dragover', function (e) {
            e.preventDefault();
        });
        window.addEventListener('dragleave', function (e) {
            e.preventDefault();
            depth = Math.max(0, depth - 1);
            if (depth === 0) hint.classList.add('hidden');
        });
        window.addEventListener('drop', function (e) {
            e.preventDefault();
            depth = 0;
            hint.classList.add('hidden');
            if (Bridge.isNative) return;  // 原生环境由 C++ 的 file-dropped 事件处理
            var files = e.dataTransfer && e.dataTransfer.files;
            if (!files || !files.length) return;
            var file = files[0];
            if (/\.(png|jpe?g|gif|webp|bmp|svg|ico|avif)$/i.test(file.name)) {
                handleImageFiles([file]);
                return;
            }
            var reader = new FileReader();
            reader.onload = function () {
                applyDoc({
                    path: '',
                    name: file.name,
                    content: String(reader.result || ''),
                    eol: 'lf',
                    bom: false,
                    mtime: 0
                });
                toast('已载入 ' + file.name + '（浏览器预览模式，未关联磁盘路径）');
            };
            reader.readAsText(file, 'utf-8');
        });
    }

    // =====================================================================
    // 标题栏按钮
    // =====================================================================
    // ---------------------------------------------------------------------
    // 标题栏拖动 / 双击最大化
    //
    // 关键点：不能在 mousedown 时立刻调用 StartDrag()。TauriCPP 的 StartDrag 会
    // 发送 WM_NCLBUTTONDOWN(HTCAPTION)，进入系统模态移动循环，第二次点击会被
    // 该循环吞掉，dblclick 永远不会触发 —— 这就是“双击标题栏没反应”的原因。
    //
    // 改为：按下时只记录位置，指针移动超过阈值（4px）才真正进入拖动；
    // 未移动的按下/抬起交给浏览器正常派发 click / dblclick。
    // ---------------------------------------------------------------------
    var TITLEBAR_DRAG_THRESHOLD = 4;

    function setupTitlebarDrag(bar) {
        var pending = null;      // { x, y, dragging }
        var suppressClick = false;

        function interactiveTarget(target) {
            return !!target.closest('button, .menu, .tb-file, a, input, select, textarea');
        }

        bar.addEventListener('mousedown', function (e) {
            if (e.button !== 0) return;
            if (interactiveTarget(e.target)) return;
            pending = { x: e.clientX, y: e.clientY, dragging: false };
        });

        // 用 mousemove 判断是否真的在拖，超过阈值才启动原生拖动
        window.addEventListener('mousemove', function (e) {
            if (!pending || pending.dragging) return;
            var dx = e.clientX - pending.x;
            var dy = e.clientY - pending.y;
            if (Math.abs(dx) < TITLEBAR_DRAG_THRESHOLD && Math.abs(dy) < TITLEBAR_DRAG_THRESHOLD) return;

            pending.dragging = true;
            suppressClick = true;   // 拖动结束后浏览器仍会派发 click，需要丢弃
            Bridge.invoke('window_start_drag', {});
            pending = null;
        });

        window.addEventListener('mouseup', function () {
            // 原生拖动是模态的，这里主要清理“只按下没移动”的情况
            pending = null;
        });

        // 拖动后用一次性的捕获阶段监听吞掉紧随其后的 click
        bar.addEventListener('click', function (e) {
            if (!suppressClick) return;
            suppressClick = false;
            e.stopPropagation();
            e.preventDefault();
        }, true);

        // 双击标题栏空白处：在最大化 / 还原之间切换
        bar.addEventListener('dblclick', function (e) {
            if (interactiveTarget(e.target)) return;
            e.preventDefault();
            toggleMaximize();
        });
    }

    function toggleMaximize() {
        return Bridge.invoke('window_toggle_maximize', {}).then(function (res) {
            if (res && typeof res.maximized === 'boolean') {
                document.body.classList.toggle('is-maximized', res.maximized);
            }
            // 再向原生确认一次，避免状态与窗口实际状态不一致
            return refreshMaxIcon();
        });
    }

    function setupTitlebar() {
        $('#btnSave').addEventListener('click', saveFile);
        $('#btnExport').addEventListener('click', exportHtml);
        $('#btnTheme').addEventListener('click', toggleTheme);
        $('#btnMin').addEventListener('click', function () { Bridge.invoke('window_minimize', {}); });
        $('#btnMax').addEventListener('click', toggleMaximize);
        $('#btnClose').addEventListener('click', requestQuit);

        setupTitlebarDrag($('#titlebar'));
    }

    function refreshMaxIcon() {
        return Bridge.invoke('window_is_maximized', {}).then(function (res) {
            var maximized = !!(res && res.maximized);
            document.body.classList.toggle('is-maximized', maximized);
            return maximized;
        });
    }

    // =====================================================================
    // 启动
    // =====================================================================
    async function boot() {
        // 启动耗时打点：写控制台，同时汇总进 #perfMarks 便于外部读取。
        // t0 用 index.html 里记录的脚本起始时刻，量的是「页面开始解析 → ready」，
        // 而不只是 boot() 内部花的时间。
        var t0 = window.__JMARK_T_START__ || performance.now();
        function mark(label) {
            if (window.__JMARK_PERF__) {
                var ms = Math.round(performance.now() - t0);
                console.log('[perf] ' + label + ': ' + ms + 'ms');
                var el = document.getElementById('perfMarks');
                if (!el) {
                    el = document.createElement('div');
                    el.id = 'perfMarks';
                    el.style.cssText = 'position:fixed;left:-9999px;top:0;';
                    document.body.appendChild(el);
                }
                el.textContent += label + '=' + ms + 'ms;';
            }
        }
        mark('boot 开始');

        elToast = $('#toast');
        elFileName = $('#fileName');
        elDirtyDot = $('#dirtyDot');

        var info = await Bridge.invoke('app_info', {});
        if (info && info.ok) state.appInfo = info;
        mark('app_info 返回');

        // 项目方（无原生桥）时隐藏窗口控制按钮，避免误导
        document.body.classList.toggle('browser-mode', !Bridge.isNative);
        // 状态栏只表达「能否直接读写本地文件」这件事，不必暴露技术栈
        $('#stEnv').textContent = Bridge.isNative ? '本地模式' : '浏览器预览';
        $('#stEnv').classList.toggle('readonly', !Bridge.isNative);

        setupMenus();
        setupPanels();
        setupShortcuts();
        setupDragDrop();
        setupTitlebar();
        renderRecent();
        syncSettingsUi();
        mark('UI 绑定完成');

        // 挂载编辑器
        var host = $('#editorHost');
        editor.onInput = function () {
            markDirty();
            updateCounts();
            scheduleDraft();
            scheduleLocalImageScan();
        };
        editor.onSelect = function () { updateCursor(); };
        editor.onFocus = function () { updateCursor(); };
        editor.onKeydown = function () { setTimeout(updateCursor, 0); };
        editor.onCount = function () { };

        showWelcome(true);

        editor.mount(host, {
            mode: state.settings.mode || 'ir',
            value: ''
        });
        mark('editor.mount 调用完成（实例尚未 ready）');
        editor.fontSize = state.settings.fontSize;
        editor.contentWidth = state.settings.contentWidth;
        editor.typewriter = !!state.settings.typewriter;
        applyTheme();

        editor.onReady = function () {
            // 注意：切换编辑模式会重建 Vditor 实例并再次进入这里，
            // 所以这里只做“每次重建后都要重放”的视图同步，不做会话恢复。
            applyTypography();
            updateModeLabel();
            updateCounts();
            if (state.settings.outline) editor.setOutline(true);
            syncMenuChecks();
        };

        // 首次挂载才恢复上次会话；否则切换模式会再跑一遍恢复逻辑、退回欢迎页
        editor.onFirstReady = function () {
            mark('editor 首次 ready');
            state.ready = true;
            restoreSession();
        };

        // 系统主题变化时（auto 模式）自动跟随
        if (window.matchMedia) {
            try {
                window.matchMedia('(prefers-color-scheme: dark)').addEventListener('change', function () {
                    if (state.settings.appearance === 'auto') {
                        applyTheme();
                        syncMenuChecks();
                    }
                });
            } catch (e) { /* 旧内核不支持 addEventListener */ }
        }

        startDirtyWatch();
        refreshTitle();
        refreshMaxIcon();
        syncMenuChecks();

        // 窗口尺寸变化后同步最大化状态（Aero Snap、任务栏菜单最大化等外部触发）
        var maxCheckTimer = 0;
        window.addEventListener('resize', function () {
            clearTimeout(maxCheckTimer);
            maxCheckTimer = setTimeout(refreshMaxIcon, 120);
        });

        // 关闭前保存草稿
        window.addEventListener('beforeunload', function () {
            saveDraftNow();
            if (state.doc.dirty) Bridge.invoke('set_dirty', { dirty: true });
        });
        setInterval(function () {
            if (state.doc.dirty) saveDraftNow();
        }, 15000);
    }

    /** 恢复上次工作状态：优先命令行指定的文件，其次草稿，最后欢迎页 */
    async function restoreSession() {
        var startupPath = state.appInfo && state.appInfo.startup_path;
        if (startupPath) {
            await openPath(startupPath, { silent: false });
            editor.focus();
            return;
        }

        var draft = Store.getDraft();
        if (draft && draft.content && draft.content.trim()) {
            var hasDiskFile = !!draft.path;
            var restore = true;
            if (hasDiskFile) {
                restore = await askConfirm(
                    '恢复未保存的内容',
                    '上次退出时有未保存的编辑内容（' + (draft.name || baseName(draft.path)) +
                    '）。\n\n是否恢复？\n（选择“从磁盘重载”将打开该文件在磁盘上的版本）',
                    { okText: '恢复', cancelText: '从磁盘重载' }
                );
            }
            if (restore) {
                state.doc.path = draft.path || '';
                state.doc.name = draft.name || (draft.path ? baseName(draft.path) : defaultDocName());
                state.doc.eol = draft.eol === 'crlf' ? 'crlf' : 'lf';
                state.doc.bom = !!draft.bom;
                state.doc.mtime = draft.mtime || 0;
                showWelcome(false);
                withApplying(function () { editor.setValue(draft.content, true); });
                refreshLocalImages(draft.content, state.doc.path);
                state.doc.dirty = true;
                refreshTitle();
                updateCounts();
                if (state.doc.path) Store.pushRecent(state.doc.path, state.doc.name);
                renderRecent();
                toast('已恢复上次未保存的内容');
                editor.focus();
                return;
            }
            Store.clearDraft();
            if (hasDiskFile) {
                await openPath(draft.path, { silent: true });
                editor.focus();
                return;
            }
        }

        showWelcome(true);
        refreshTitle();
    }

    // 暴露给编辑器工具栏（插入图片按钮）与 Vditor 的 upload.handler
    window.Jmark = {
        insertImage: insertImage,
        handleImageFiles: handleImageFiles,
        openPath: openPath,
        save: saveFile,
        // 工具栏最右侧的大纲开关
        toggleOutline: toggleOutline,
        outlineEnabled: function () { return !!editor.outlineEnabled; }
    };

    var booted = false;
    function start() {
        if (booted) return;
        booted = true;
        boot();
    }
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', start);
    } else {
        start();
    }
})();
