/* SPDX-License-Identifier: Apache-2.0 */
(function () {
    "use strict";

    const storageKey = "cambold.viewer.language";
    const normalise = value => String(value).replace(/\s+/g, " ").trim();
    const supported = value => value === "zh" || value === "en";
    const exact = new Map(), patterns = [];
    const textSources = new WeakMap(), attributeSources = new WeakMap();
    const escape = value => value.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
    for (const pair of window.CamBoldMessages || []) {
        for (const source of pair.slice(0, 2)) {
            const key = normalise(source);
            if (!/\{\d+\}/.test(key)) {
                exact.set(key, pair);
                continue;
            }
            const slots = [];
            let offset = 0, expression = "^";
            for (const match of key.matchAll(/\{(\d+)\}/g)) {
                expression += escape(key.slice(offset, match.index)) + "(.*?)";
                slots.push(Number(match[1]));
                offset = match.index + match[0].length;
            }
            expression += escape(key.slice(offset)) + "$";
            patterns.push({pair, slots, regex: new RegExp(expression), prefix: key.split(/\{\d+\}/)[0]});
        }
    }
    // Specific messages take precedence over generic punctuation patterns.
    patterns.sort((a, b) => b.prefix.length - a.prefix.length);

    let language, selection = 0;
    try { language = window.parent !== window ? window.parent.CamBoldI18n?.language : null; } catch (_) {}
    if (!supported(language)) {
        try { language = localStorage.getItem(storageKey); } catch (_) {}
    }
    if (!supported(language)) language = /^zh\b/i.test(navigator.language || "zh") ? "zh" : "en";

    function translate(value, depth = 0) {
        if (typeof value !== "string" || !value || depth > 5) return value;
        const key = normalise(value), index = language === "zh" ? 1 : 0;
        const pair = exact.get(key);
        if (pair) return pair[index];
        if (value.includes("\n")) return value.split("\n").map(line => translate(line, depth + 1)).join("\n");
        if (!/[A-Za-z\u3400-\u9fff]/.test(key)) return value;
        for (const pattern of patterns) {
            if (!key.startsWith(pattern.prefix)) continue;
            const match = pattern.regex.exec(key);
            if (!match) continue;
            const args = [];
            pattern.slots.forEach((slot, i) => {
                args[slot] = pattern.pair[2]?.includes(slot) ? match[i + 1] : translate(match[i + 1], depth + 1);
            });
            return pattern.pair[index].replace(/\{(\d+)\}/g, (_, slot) => args[slot] ?? "");
        }
        return value;
    }

    function apply(root = document) {
        document.documentElement.lang = language === "zh" ? "zh-CN" : "en";
        const skip = "script,style,code,pre,textarea,canvas,.xterm,[translate=no],[data-i18n-skip]";
        const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
        let node;
        while ((node = walker.nextNode())) {
            if (!node.parentElement || node.parentElement.closest(skip) || !node.nodeValue.trim()) continue;
            // Keep the source to avoid ambiguous reverse translations after repeated switches.
            const previous = textSources.get(node);
            const source = previous?.rendered === node.nodeValue ? previous.source : node.nodeValue;
            const translated = translate(source);
            const leading = source.match(/^\s*/)[0], trailing = source.match(/\s*$/)[0];
            const rendered = leading + translated.trim() + trailing;
            if (rendered !== node.nodeValue) node.nodeValue = rendered;
            textSources.set(node, {source, rendered});
        }
        for (const element of root.querySelectorAll("[title],[alt],[aria-label],[placeholder]")) {
            if (element.closest(skip)) continue;
            for (const attribute of ["title", "alt", "aria-label", "placeholder"]) {
                if (!element.hasAttribute(attribute)) continue;
                let sources = attributeSources.get(element);
                if (!sources) attributeSources.set(element, sources = new Map());
                const current = element.getAttribute(attribute), previous = sources.get(attribute);
                const source = previous?.rendered === current ? previous.source : current;
                const rendered = translate(source);
                if (current !== rendered) element.setAttribute(attribute, rendered);
                sources.set(attribute, {source, rendered});
            }
        }
        const button = document.getElementById("language-switch");
        if (button) {
            button.textContent = language === "zh" ? "English" : "中文";
            button.lang = language === "zh" ? "en" : "zh-CN";
            button.title = language === "zh" ? "切换为英文" : "Switch to Chinese";
            button.setAttribute("aria-label", button.title);
        }
    }

    function receive(next) {
        if (!supported(next)) return;
        language = next;
        apply();
        window.dispatchEvent(new CustomEvent("camboldlanguagechange", {detail: {language}}));
        for (const frame of document.querySelectorAll("iframe")) {
            try { frame.contentWindow.CamBoldI18n?.receive(next); } catch (_) {}
        }
    }

    async function setLanguage(next) {
        if (!supported(next)) return false;
        try {
            if (window.parent !== window && window.parent.CamBoldI18n)
                return window.parent.CamBoldI18n.setLanguage(next);
        } catch (_) {}
        ++selection;
        try { localStorage.setItem(storageKey, next); } catch (_) {}
        receive(next);
        // Native persistence also covers WebViews with ephemeral browser storage.
        if (typeof window.host_set_language === "function") {
            try { return Boolean(await window.host_set_language(next)); } catch (_) { return false; }
        }
        return true;
    }

    window.CamBoldI18n = {
        t: translate, apply, receive, setLanguage,
        get language() { return language; },
        get locale() { return language === "zh" ? "zh-CN" : "en-US"; },
    };
    function ready() {
        apply();
        document.getElementById("language-switch")?.addEventListener("click", () => setLanguage(language === "zh" ? "en" : "zh"));
        if (window.parent === window && typeof window.host_get_language === "function") {
            const requestedAt = selection;
            Promise.resolve(window.host_get_language()).then(saved => {
                if (selection === requestedAt && supported(saved)) receive(saved);
            }).catch(() => {});
        }
    }
    if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", ready, {once: true});
    else ready();
    window.addEventListener("storage", event => {
        if (event.key === storageKey && supported(event.newValue)) receive(event.newValue);
    });
})();
