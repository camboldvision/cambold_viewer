// SPDX-License-Identifier: Apache-2.0
(() => {
    "use strict";
    if (typeof window.host_ota !== "function") return;
    const el = name => document.getElementById("ota-" + name);
    const t = (zh, en) => window.CamBoldI18n.language === "zh" ? zh : en;
    const call = async (...args) => JSON.parse(await window.host_ota(...args));
    const dialog = el("dialog");
    let busy = false;
    let camera = "";
    let selected = null;
    let last = null;
    const stages = {
        verify: ["正在校验升级包", "Verifying package"],
        connect: ["正在核对相机", "Checking camera identity"],
        prepare: ["正在启动升级程序", "Preparing camera"],
        upload: ["正在通过 USB Bulk 传输升级包", "Transferring via USB bulk"],
        check: ["相机正在验证固件", "Verifying on camera"],
        install: ["正在安装，请保持供电", "Installing. Keep power connected"],
        reboot: ["相机正在重启或写入系统，请勿拔线", "Rebooting or writing system. Keep USB connected"],
        reconnect: ["正在复核相机和升级结果", "Checking device and update receipt"],
        done: ["升级成功，相机已重新连接", "Update complete. Camera reconnected"],
    };
    const errors = {
        receipt: ["上次升级没有成功回执", "No successful receipt for the last update"],
        busy: ["请先停止录制、SLAM 和标定任务", "Stop recording, SLAM and calibration first"],
        disconnected: ["请连接相机并等待 USB 终端就绪", "Connect the camera and wait for the USB terminal"],
        transport: ["USB 传输中断，请等待终端恢复后重试", "USB transfer interrupted. Wait for the terminal to recover and retry"],
        login: ["相机终端忙或默认登录不可用，请退出终端任务后重试", "Check the USB shell and default login"],
        signature: ["签名无效，请使用官方升级包", "Invalid signature. Select an official package"],
        header: ["无法识别升级包格式", "Unrecognized update package format"],
        size: ["升级包大小不符，请重新获取文件", "Incorrect package size. Download it again"],
        truncated: ["升级包不完整，请重新获取文件", "Incomplete package. Download it again"],
        model: ["升级包与相机型号不匹配", "Package does not match the camera model"],
        version: ["请选择版本号为「主版本.次版本」的升级包", "Select a package with a major.minor version number"],
        incompatible: ["升级包与 Viewer 的主版本不同，请使用同一主版本的 Viewer", "Use a Viewer with the same major version as the update package"],
        digest: ["升级包校验失败，请重新获取文件", "Damaged package. Download it again"],
        serial: ["相机没有可用的唯一序列号", "Camera does not have a unique serial number"],
        space: ["相机可用空间不足", "Not enough free storage on camera"],
        changed: ["相机或文件已更换，请重新选择", "Camera or package changed. Select again"],
        reboot: ["相机未按预期重启，请检查终端", "Camera did not reboot. Check its terminal"],
        reconnect: ["未能确认升级结果，请检查相机连接", "Update unconfirmed. Check camera connection"],
    };
    function labels() {
        el("open").hidden = false;
        el("title").textContent = el("open").textContent = t("固件升级", "Firmware update");
        el("start").textContent = t("开始升级", "Update");
        el("close").textContent = t("关闭", "Close");
        el("file").textContent = selected?.name || t("选择 .ota 升级包…", "Select .ota package…");
        el("next").textContent = selected?.version || "—";
        el("current-label").textContent = t("上次 OTA", "Last OTA");
        el("next-label").textContent = t("升级包版本", "Package version");
        el("read").textContent = t("读取版本", "Read version");
        if (last) renderVersion(last);
    }
    function renderVersion(state) {
        last = state;
        const version = state.connected ? state.ota_version : "";
        const summary = version ? t("上次 OTA ", "Last OTA ") + version : "";
        el("summary").textContent = el("summary").title = summary;
        if (!dialog.open || busy) return;
        const same = state.connected && camera === state.device_serial;
        if (!same) {
            el("current").textContent = "—";
            el("read").hidden = true;
            el("start").disabled = true;
            return;
        }
        el("current").textContent = version || (state.ota_checked ? t("暂无记录", "No record") : "");
        el("read").hidden = !!(version || state.ota_checked);
    }
    window.updateOtaVersion = renderVersion;

    function lock(value) {
        busy = value;
        el("close").disabled = el("file").disabled = el("read").disabled = value;
        el("start").disabled = true;
    }
    function message(text, failed = false) {
        el("state").textContent = text;
        el("state").classList.toggle("error", failed);
    }
    function fail(error) {
        lock(false);
        const code = String(error.message || error).trim();
        message(Array.isArray(errors[code]) ? t(...errors[code]) :
            t("升级未完成，请检查相机连接和升级包后重试。", "Update incomplete. Check the camera connection and package, then retry."), true);
    }
    function warning() {
        message(t("升级期间相机会自动重启。请保持 USB 连接和供电。", "The camera will restart automatically. Keep USB and power connected."));
    }
    labels();
    window.addEventListener("camboldlanguagechange", labels);
    dialog.addEventListener("cancel", event => { if (busy) event.preventDefault(); });
    el("close").onclick = () => dialog.close();
    el("open").onclick = async () => {
        selected = null;
        camera = "";
        labels();
        el("read").hidden = true;
        el("current").textContent = "—";
        lock(false);
        el("info").textContent = el("target").textContent = "";
        el("progress").hidden = true;
        dialog.showModal();
        try {
            const state = await window.host_get_state();
            if (!state.connected || !state.device_serial) throw Error("disconnected");
            camera = state.device_serial;
            el("target").textContent = state.device_name + " · " + camera;
            renderVersion(state);
            warning();
        } catch (e) { fail(e); }
    };
    el("read").onclick = async () => {
        if (busy) return;
        if (!document.getElementById("tab-terminal").hidden) {
            message(t("请先结束终端任务，切回相机页再读取版本。", "Finish terminal tasks and switch to Camera before reading the version."), true);
            return;
        }
        lock(true);
        message(t("正在读取相机版本…", "Reading version…"));
        try {
            const r = await call("version", camera);
            if (!r.ok) throw Error(r.error);
            for (;;) {
                const p = await call("poll");
                if (p.error) throw Error(p.error);
                if (p.phase === "read") break;
                await new Promise(resolve => setTimeout(resolve, 160));
            }
            warning();
        } catch (e) {
            message(errors[e.message] ? t(...errors[e.message]) :
                t("无法读取版本，请检查相机连接。", "Could not read version. Check the camera connection."), true);
        } finally {
            lock(false);
            const state = await window.host_get_state();
            renderVersion(state);
            el("start").disabled = !selected || !state.connected || camera !== state.device_serial;
        }
    };
    el("file").onclick = async () => {
        try {
            el("start").disabled = true;
            el("progress").hidden = true;
            el("info").textContent = el("info").title = "";
            selected = null;
            labels(); warning();
            const p = await call("select");
            if (p.cancel) return;
            if (p.error) throw Error(p.error);
            if (p.serial !== camera) throw Error("changed");
            selected = p;
            labels();
            el("info").textContent = (p.size / 1048576).toFixed(1) + " MiB";
            el("start").disabled = false;
        } catch (e) { fail(e); }
    };
    el("start").onclick = async () => {
        if (busy) return;
        lock(true);
        try {
            const s = await window.host_get_state();
            if (!s.connected || s.device_serial !== camera) throw Error("changed");
            if (s.local_bag || s.stereo_config_locked || document.getElementById("tab-calibration").classList.contains("active"))
                throw Error("busy");
            await window.stopPreviewForUpdate();
            const r = await call("start");
            if (!r.ok) throw Error(r.error);
            el("progress").hidden = false;
            for (;;) {
                const p = await call("poll");
                if (p.error) throw Error(p.error);
                el("progress").value = p.pct;
                message(t(...stages[p.phase]) + " · " + p.pct + "%");
                if (p.phase === "done") break;
                await new Promise(resolve => setTimeout(resolve, 280));
            }
            lock(false);
            renderVersion(await window.host_get_state());
        } catch (e) { fail(e); }
    };
})();
