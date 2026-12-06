/**
 * 前端持久化：设置、最近文件、草稿。
 *
 * 存储：localStorage（WebView2 会按应用数据目录持久化，重启后仍在）。
 * 同步 API —— 设置项在渲染 UI 时会被频繁读取，没必要包成 Promise。
 */
(function () {
    'use strict';

    var K_SETTINGS = 'jmark.settings.v1';
    var K_RECENT = 'jmark.recent.v1';
    var K_DRAFT = 'jmark.draft.v1';

    var DEFAULT_SETTINGS = {
        palette: 'bloom',         // bloom | lilac | mocha | neon（见 css/themes.css）
        appearance: 'auto',       // auto | light | dark
        contentTheme: 'light',    // Vditor 正文配色
        codeTheme: 'github',      // Vditor 代码高亮
        mode: 'ir',               // ir | wysiwyg | sv
        fontSize: 15,             // 正文字号 px
        contentWidth: 820,        // 正文最大宽度 px
        autoSave: true,           // 自动保存草稿
        outline: false,           // 大纲是否展开
        typewriter: false,        // 打字机模式
        zoom: 1                   // 界面缩放（字号倍率）
    };

    function readJson(key, fallback) {
        try {
            var raw = localStorage.getItem(key);
            if (!raw) return fallback;
            var obj = JSON.parse(raw);
            return (obj && typeof obj === 'object') ? obj : fallback;
        } catch (_) {
            return fallback;
        }
    }

    function writeJson(key, value) {
        try {
            localStorage.setItem(key, JSON.stringify(value));
            return true;
        } catch (e) {
            // 配额超限（大文档 + 长历史）时静默失败，不打断编辑
            console.warn('[store] 写入失败', key, e);
            return false;
        }
    }

    // ---- 设置 ----

    function getSettings() {
        var saved = readJson(K_SETTINGS, {});
        var out = {};
        Object.keys(DEFAULT_SETTINGS).forEach(function (k) {
            out[k] = Object.prototype.hasOwnProperty.call(saved, k) ? saved[k] : DEFAULT_SETTINGS[k];
        });
        return out;
    }

    function patchSettings(patch) {
        var next = getSettings();
        Object.keys(patch || {}).forEach(function (k) {
            if (Object.prototype.hasOwnProperty.call(DEFAULT_SETTINGS, k)) {
                next[k] = patch[k];
            }
        });
        writeJson(K_SETTINGS, next);
        return next;
    }

    // ---- 最近文件 ----

    function getRecent() {
        var list = readJson(K_RECENT, { list: [] }).list;
        return Array.isArray(list) ? list.filter(function (it) {
            return it && typeof it.path === 'string' && it.path;
        }) : [];
    }

    function saveRecent(list) {
        writeJson(K_RECENT, { list: list, at: Date.now() });
        return list;
    }

    function pushRecent(path, name) {
        if (!path) return getRecent();
        var lower = String(path).toLowerCase();
        var list = getRecent().filter(function (it) {
            return it.path.toLowerCase() !== lower;
        });
        list.unshift({ path: path, name: name || path, at: Date.now() });
        return saveRecent(list.slice(0, 12));
    }

    function removeRecent(path) {
        var lower = String(path).toLowerCase();
        return saveRecent(getRecent().filter(function (it) {
            return it.path.toLowerCase() !== lower;
        }));
    }

    function clearRecent() {
        return saveRecent([]);
    }

    // ---- 草稿 ----

    function saveDraft(draft) {
        return writeJson(K_DRAFT, {
            path: draft.path || '',
            name: draft.name || '',
            content: draft.content || '',
            eol: draft.eol || 'lf',
            bom: !!draft.bom,
            dirty: !!draft.dirty,
            mtime: draft.mtime || 0,
            at: Date.now()
        });
    }

    function getDraft() {
        var d = readJson(K_DRAFT, null);
        if (!d || typeof d.content !== 'string') return null;
        return d;
    }

    function clearDraft() {
        try {
            localStorage.removeItem(K_DRAFT);
        } catch (_) { /* ignore */ }
    }

    window.Store = {
        DEFAULT_SETTINGS: DEFAULT_SETTINGS,
        getSettings: getSettings,
        patchSettings: patchSettings,
        getRecent: getRecent,
        pushRecent: pushRecent,
        removeRecent: removeRecent,
        clearRecent: clearRecent,
        saveDraft: saveDraft,
        getDraft: getDraft,
        clearDraft: clearDraft
    };
})();
