/**
 * 桥接层：优先使用 TauriCPP 注入的原生桥（window.__tauricpp__）；
 * 在普通浏览器中打开本页时自动降级为 mock，便于脱离 C++ 调试前端。
 */
(function () {
    'use strict';

    var MOCK_STORE_KEY = 'jmark.mock.file';
    var MOCK_PATH_KEY = 'jmark.mock.path';

    function api() {
        return (window.__tauricpp__ && window.__tauricpp__.invoke) ? window.__tauricpp__ : null;
    }

    // ---- 全局错误上报（原生环境写日志文件，便于排障） ----
    window.addEventListener('error', function (e) {
        var a = api();
        if (!a) return;
        var msg = (e && e.message ? e.message : String(e)) +
            (e && e.filename ? ' @ ' + e.filename + ':' + e.lineno : '') +
            (e && e.error && e.error.stack ? '\n' + e.error.stack : '');
        try { a.invoke('log_error', { message: msg }); } catch (_) { /* ignore */ }
    });
    window.addEventListener('unhandledrejection', function (e) {
        var a = api();
        if (!a) return;
        var r = e && e.reason;
        try { a.invoke('log_error', { message: 'unhandledrejection: ' + (r && r.stack ? r.stack : String(r)) }); } catch (_) { /* ignore */ }
    });

    // ---- 浏览器 mock ----
    function downloadText(name, text, mime) {
        var blob = new Blob([text], { type: (mime || 'text/plain') + ';charset=utf-8' });
        var url = URL.createObjectURL(blob);
        var a = document.createElement('a');
        a.href = url;
        a.download = name || 'jmark.txt';
        a.click();
        setTimeout(function () { URL.revokeObjectURL(url); }, 1000);
    }

    function mockInvoke(cmd, args) {
        args = args || {};
        switch (cmd) {
            case 'app_info':
                return { ok: true, version: '1.0.2', vditor: '4.0.1', framework: 'Browser Mock', startup_path: '' };
            case 'open_file':
            case 'open_path': {
                var raw = localStorage.getItem(MOCK_STORE_KEY);
                if (raw == null) return { ok: false, reason: 'cancel' };
                return {
                    ok: true,
                    path: localStorage.getItem(MOCK_PATH_KEY) || '浏览器草稿.md',
                    name: '浏览器草稿.md',
                    content: raw,
                    eol: 'lf',
                    bom: false,
                    mtime: Date.now(),
                    size: raw.length
                };
            }
            case 'save_file':
            case 'save_file_as': {
                var p = args.path || '浏览器草稿.md';
                localStorage.setItem(MOCK_STORE_KEY, args.content || '');
                localStorage.setItem(MOCK_PATH_KEY, p);
                return { ok: true, path: p, name: p.split(/[\\/]/).pop(), mtime: Date.now(), size: (args.content || '').length };
            }
            case 'file_stat':
                return localStorage.getItem(MOCK_STORE_KEY) == null
                    ? { ok: false, reason: 'missing' }
                    : { ok: true, path: args.path, mtime: Date.now(), size: 0 };
            case 'read_image':
            case 'pick_image':
                return { ok: false, reason: 'unsupported_in_browser' };
            case 'save_export':
                downloadText(args.default_name || 'export.txt', args.content || '', 'application/octet-stream');
                return { ok: true, path: args.default_name || '', name: args.default_name || '' };
            case 'window_start_drag':
            case 'window_minimize':
            case 'window_close':
                return { success: true };
            case 'window_toggle_maximize':
                return { maximized: false };
            case 'window_is_maximized':
                return { maximized: false };
            case 'set_title':
                document.title = args.title || 'Jmark';
                return { success: true };
            case 'set_dirty':
                return { success: true };
            case 'open_url':
                window.open(args.url || '', '_blank', 'noopener');
                return { ok: true };
            case 'reveal_in_explorer':
                return { ok: false, reason: 'unsupported_in_browser' };
            case 'clipboard_write':
                if (navigator.clipboard && navigator.clipboard.writeText) {
                    navigator.clipboard.writeText(args.text || '');
                    return { ok: true };
                }
                return { ok: false };
            case 'log_error':
                console.error('[jmark]', args.message || '');
                return { success: true };
            default:
                return { ok: false, reason: 'unknown_cmd: ' + cmd };
        }
    }

    // 原生调用超时保护：C++ 端若未回包，避免 Promise 永远挂起
    function invokeWithTimeout(a, cmd, args, timeoutMs) {
        return new Promise(function (resolve, reject) {
            var settled = false;
            var timer = setTimeout(function () {
                if (settled) return;
                settled = true;
                reject(new Error('timeout: ' + cmd));
            }, timeoutMs || 120000);
            a.invoke(cmd, args).then(function (res) {
                if (settled) return;
                settled = true;
                clearTimeout(timer);
                resolve(res);
            }, function (err) {
                if (settled) return;
                settled = true;
                clearTimeout(timer);
                reject(err);
            });
        });
    }

    async function invoke(cmd, args) {
        try {
            var a = api();
            if (a) return await invokeWithTimeout(a, cmd, args || {});
            return mockInvoke(cmd, args || {});
        } catch (err) {
            console.error('[bridge]', cmd, err);
            return { ok: false, reason: String(err && err.message ? err.message : err) };
        }
    }

    window.Bridge = {
        invoke: invoke,
        get isNative() { return !!api(); },
        downloadText: downloadText
    };
})();
