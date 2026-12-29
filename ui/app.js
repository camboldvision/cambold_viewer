/* SPDX-License-Identifier: Apache-2.0 */
(function () {
    "use strict";
    const tr = window.CamBoldI18n.t;

    const state = {
        media: null,
        bagRecording: false,
        bagDismissed: false,
        refreshTimer: null,
        previewResizeObserver: null,
        previewRotated: false,
        devicesKey: "",
        devicePollTick: 0,
        switchingDevice: false,
    };

    const $ = (id) => document.getElementById(id);

    function fitPreviewVideo() {
        const video = $("preview");
        const box = video && video.parentElement;
        if (!video || !box) return;

        const boxWidth = box.clientWidth;
        const boxHeight = box.clientHeight;
        if (boxWidth <= 0 || boxHeight <= 0) return;

        const sourceWidth = video.width;
        const sourceHeight = video.height;
        const rotated = state.previewRotated;
        const scale = Math.min(
            boxWidth / (rotated ? sourceHeight : sourceWidth),
            boxHeight / (rotated ? sourceWidth : sourceHeight),
        );
        if (!Number.isFinite(scale) || scale <= 0) return;

        // Give the replaced element its exact contained size.  This avoids
        // relying on a browser's cover/contain sizing heuristics, which can
        // otherwise size the video from width alone and crop its bottom.
        video.style.width = Math.max(1, Math.floor(sourceWidth * scale)) + "px";
        video.style.height =
            Math.max(1, Math.floor(sourceHeight * scale)) + "px";
        video.style.objectFit = "contain";
        video.style.transform =
            "translate(-50%, -50%)" + (rotated ? " rotate(90deg)" : "");
    }

    function invoke(name, ...args) {
        try {
            if (typeof window[name] !== "function")
                return Promise.resolve(null);
            return Promise.resolve(window[name](...args));
        } catch (error) {
            report(error && error.message ? error.message : String(error));
            return Promise.resolve(null);
        }
    }

    function report(message) {
        const connection = $("connection");
        if (connection) connection.title = tr(message || "");
        const previewEmpty = $("preview-empty");
        if (previewEmpty && message && !state.media)
            $("preview-empty-text").textContent = tr(message);
        if (message && typeof console !== "undefined") console.warn(message);
    }

    function setConnection(stateName) {
        const element = $("connection");
        if (!element) return;
        const online = stateName === "online";
        const waiting =
            stateName === "waiting" ||
            stateName === "handshake" ||
            stateName === "reconnecting";
        element.className =
            "badge " + (online ? "online" : waiting ? "waiting" : "offline");
        element.textContent = tr(online
            ? "online"
            : waiting
              ? stateName
              : "offline");
    }

    function setBagRecording(active, name) {
        state.bagRecording = !!active;
        if (active) state.bagDismissed = false;
        const button = $("bag-action");
        if (!button) return;
        button.textContent = tr(state.bagRecording
            ? "Stop recording"
            : "Record rosbag...");
        button.classList.toggle("danger", state.bagRecording);
        button.title = tr(state.bagRecording
            ? "Recording " + (name || "capture.bag")
            : "Record a rosbag");
    }

    function updateBagStatus(remote) {
        const b = remote.bag_stats;
        const active = remote.local_bag;
        const strip = $("bag-status");
        strip.hidden = !b || (!b.images && !b.imu) || (!active && state.bagDismissed);
        if (strip.hidden) return;
        $("bag-phase").textContent = tr(!active ? "Recording stopped" :
            b.waiting ? "Waiting for fresh frames" : "Recording");
        $("bag-dismiss").hidden = active;
        const rates = [], warnings = [];
        if (b.images) {
            const rx = active ? tr("Received") + " " + remote.image_fps.toFixed(1) + " / " : "";
            rates.push(rx + tr("Written") + " " + b.fps.toFixed(1) + " fps  ·  " +
                tr(b.pairs + " stereo pairs") + "  ·  " + tr("Dropped pairs") + " " + (b.missing + b.dropped));
            if (b.missing) warnings.push(tr("Missing at input") + " " + b.missing);
            if (b.dropped) warnings.push(tr("Recorder drops") + " " + b.dropped);
            if (b.stale) rates.push(tr("Stale pairs skipped") + " " + b.stale);
            if (b.invalid) rates.push(tr("Invalid or duplicate pairs") + " " + b.invalid);
        }
        if (b.imu) {
            rates.push("IMU " + tr("Written") + " " + b.hz.toFixed(1) + " Hz  ·  " +
                tr(b.samples + " samples"));
            if (b.imu_dropped) warnings.push(tr("Dropped IMU samples") + " " + b.imu_dropped);
        }
        if (b.error) warnings.push(tr(b.error));
        $("bag-rates").textContent = rates.join("     ");
        $("bag-warning").textContent = warnings.join("   ");
    }

    function openBagModal() {
        if (state.bagRecording) return;
        const modal = $("bag-modal");
        if (!modal) return;
        modal.hidden = false;
        const input = $("bag-name");
        input.focus();
        input.select();
    }

    function setBagError(message) {
        const element = $("bag-error");
        if (!element) return;
        element.textContent = tr(message || "");
        element.hidden = !message;
    }

    function closeBagModal() {
        const modal = $("bag-modal");
        if (modal) modal.hidden = true;
        setBagError("");
    }

    async function refreshDevices(selectedId) {
        const select = $("device-select");
        if (!select) return;
        const raw = await invoke("host_list_devices");
        let devices = [];
        try {
            devices = raw ? JSON.parse(raw) : [];
        } catch (_) {
            devices = [];
        }
        if (!Array.isArray(devices)) devices = [];
        const activeId = typeof selectedId === "string" ? selectedId : "";
        const key = devices.map((d) => `${d.id}|${d.serial}|${d.product}|${d.location}`).join(";;") + "::" + activeId;
        if (state.devicesKey === key) return;
        state.devicesKey = key;
        select.replaceChildren();
        if (devices.length === 0) {
            select.add(new Option(tr("No camera detected"), ""));
            select.disabled = true;
            return;
        }
        select.disabled = state.switchingDevice;
        const activeLower = activeId.toLowerCase();
        const matched = activeId
            ? devices.find((d) => String(d.id || "").toLowerCase() === activeLower)
            : null;
        // Only the host's selected device may appear selected. Selecting the
        // sole remaining camera here would prevent a user change event.
        if (!matched) {
            select.add(new Option(tr("Select a camera..."), ""));
        }
        for (const dev of devices) {
            const labelBase = (dev.product && dev.product.trim()) ? dev.product.trim() : "CamBold";
            const suffix = dev.serial || dev.id || dev.location || "";
            const label = suffix ? `${labelBase} (${suffix})` : labelBase;
            select.add(new Option(label, dev.id));
        }
        select.value = matched ? matched.id : "";
    }

    async function onDeviceSelected() {
        const select = $("device-select");
        if (!select || state.switchingDevice) return;
        const targetId = select.value;
        if (!targetId) return;
        state.switchingDevice = true;
        select.disabled = true;
        try {
            if (state.media) await stopPreview();
            const raw = await invoke("host_select_device", targetId);
            const res = raw ? JSON.parse(raw) : { ok: false };
            if (!res.ok) report(res.error || "Unable to switch camera");
            state.devicesKey = "";
            await refreshState();
        } catch (error) {
            report(error && error.message ? error.message : String(error));
        } finally {
            state.switchingDevice = false;
            select.disabled = false;
        }
    }

    async function refreshState() {
        const remote = await invoke("host_get_state");
        if (!remote) return;
        if (typeof remote.local_bag === "boolean" && state.bagRecording !== remote.local_bag)
            setBagRecording(remote.local_bag);
        updateBagStatus(remote);
        if (state.media && state.media.session === remote.preview_session) {
            if (!remote.uvc_busy && !remote.native_uvc) {
                await stopPreview();
                report(remote.uvc_error || "UVC stream stopped. Check the camera and start preview again.");
            } else if (remote.native_uvc) {
                const waiting = !state.media.drawn || !remote.image_fps;
                $("preview-empty").hidden = !waiting;
                if (waiting) $("preview-empty-text").textContent = tr("Waiting for camera frames...");
                const stats = $("preview-stats");
                stats.textContent = (state.media.codec || "UVC") + " · " + tr("Draw") + " " + Number(remote.preview_fps || 0).toFixed(1) +
                    " fps · " + tr("SDK to draw") + " " + Number(remote.preview_ms || 0).toFixed(1) + " ms";
                const preview = $("preview");
                stats.title = (state.media.drawn ? preview.width + " × " + preview.height + " · " : "") +
                    (state.media.codec || "UVC") + " · " + tr("Skipped previews") + " " + remote.preview_skipped;
            }
        }
        const rotated = Number(remote.stereo?.projection || 0) === 1;
        if (state.previewRotated !== rotated) {
            state.previewRotated = rotated;
            fitPreviewVideo();
        }
        if (window.updateStereoState) window.updateStereoState(remote);

        setConnection(
            remote.connection_state ||
                (remote.connected ? "online" : "offline"),
        );
        const deviceName =
            typeof remote.device_name === "string" && remote.device_name.trim()
                ? remote.device_name.trim()
                : "CamBold";
        $("device-name").textContent = deviceName;
        $("device-name").title = deviceName;
        $("viewer-version").textContent = "Viewer v" + remote.viewer_version;
        $("viewer-version").title = "SDK " + remote.sdk_version;
        window.updateOtaVersion?.(remote);
        document.title = deviceName;
        const activeDevId = remote.device_serial || remote.device_id || remote.selected_device_id || "";
        const portLine = tr((remote.control_port || "control bulk not found") +
            (remote.debug_port ? "  /  " + remote.debug_port : ""));
        $("ports").textContent = activeDevId ? `${portLine}  ·  ${activeDevId}` : portLine;
        if (state.devicePollTick++ % 3 === 0 || !remote.connected) {
            await refreshDevices(remote.selected_device_id || remote.device_id || "");
        }
        const valid = remote.connected ? Number(remote.settings_valid || 0) : 0;
        const recordingImu = remote.local_bag && remote.bag_stats?.imu;
        $("imu-output").disabled = !(valid & 2) || !!remote.imu_upload_blocked || recordingImu;
        $("imu-output").parentElement.title = tr(remote.imu_upload_blocked
            ? "IMU upload is disabled during dense reconstruction; the on-board algorithm still uses IMU data."
            : recordingImu ? "Stop recording before disabling IMU output." : "");
        $("bag-imu").disabled = !!remote.imu_upload_blocked;
        if (remote.imu_upload_blocked) $("bag-imu").checked = false;
        $("imu-output").checked = !!(valid & 2) && !!remote.imu;
        const rates =
            valid & 1 && Array.isArray(remote.frame_rates)
                ? remote.frame_rates.filter(
                      (rate) => Number.isInteger(rate) && rate > 0,
                  )
                : [];
        // The confirmed current rate can precede a capability update during
        // a mode switch, or come from older firmware with an incomplete list.
        if (valid & 1 && Number.isInteger(remote.frame_rate) &&
            remote.frame_rate > 0 && !rates.includes(remote.frame_rate))
            rates.push(remote.frame_rate);
        const optionsKey = rates.join(",");
        if (state.frameRateOptionsKey !== optionsKey) {
            $("fps").replaceChildren();
            if (!rates.length)
                $("fps").add(new Option(tr("Waiting for board..."), ""));
            for (const rate of rates)
                $("fps").add(new Option(tr(rate + " fps"), String(rate)));
            state.frameRateOptionsKey = optionsKey;
        }
        $("fps").disabled = !(valid & 1) || !rates.length;
        if (valid & 1) $("fps").value = String(remote.frame_rate);
        $("image-rate").textContent =
            tr(Number(remote.image_fps || 0).toFixed(1) + " Hz");
        $("imu-rate").textContent =
            tr(Number(remote.imu_fps || 0).toFixed(1) + " Hz");
        const bigMHz = Number(remote.cpu_big_current_mhz);
        $("cpu-frequency").textContent = tr(remote.connected && bigMHz > 0
            ? bigMHz >= 1000 ? `${(bigMHz / 1000).toFixed(3)} GHz` : `${bigMHz.toFixed(0)} MHz`
            : "--");
        if (remote.last_error) report(remote.last_error);

        if (
            remote.connection_state === "online" &&
            typeof window.syncTerminalSize === "function"
        )
            window.syncTerminalSize();

        try {
            const metrics = JSON.parse(remote.metrics || "{}");
            const total = Number(metrics.mem_total_kb || 0);
            const used = Number(metrics.mem_used_kb || 0);
            $("cpu").textContent =
                tr(Number(metrics.cpu_percent || 0).toFixed(1) + "%");
            $("memory").textContent =
                tr((total ? (100 * used) / total : 0).toFixed(1) + "%");
            $("temperature").textContent =
                tr((Number(metrics.temperature_millideg || 0) / 1000).toFixed(1) +
                " C");
        } catch (_) {
            $("cpu").textContent = tr("--");
            $("memory").textContent = tr("--");
            $("temperature").textContent = tr("--");
        }
    }

    window.stopPreviewForUpdate = async () => {
        if (state.media) await stopPreview();
    };
    async function stopPreview() {
        closeAvc(state.media);
        state.media?.abort.abort();
        state.media = null;
        $("preview").hidden = true;
        $("preview-stats").textContent = "UVC";
        $("preview-stats").title = "";
        $("preview-empty").hidden = false;
        $("preview-empty-text").textContent = tr("Start preview to view the camera");
        $("preview-toggle").textContent = tr("Start preview");
        await invoke("host_stop_uvc");
    }

    const webview = window.chrome?.webview;
    const sharedPreview = !!webview?.releaseBuffer;
    if (sharedPreview) {
        webview.addEventListener("sharedbufferreceived", async (event) => {
            const [session, ticket] = event.additionalData;
            const data = event.getBuffer();
            try {
                if (state.media?.session === session)
                    await window.showPreviewFrame(session, ticket, data);
            } finally {
                webview.releaseBuffer(data);
            }
        });
    }

    const canDecodeAvc = typeof VideoDecoder === "function" &&
        typeof EncodedVideoChunk === "function";

    function closeAvc(media) {
        if (!media) return;
        if (media.decoder && media.decoder.state !== "closed") media.decoder.close();
        media.decoder = null;
        media.rejectFrame?.(new Error("H.264 preview stopped"));
    }

    // Every packet is one complete key frame. The host sends the next ticket
    // only after acknowledgement, so the decoder never accumulates a queue.
    function decodeAvc(media, bytes, ticket) {
        if (!media.decoder) {
            media.decoder = new VideoDecoder({
                output: frame => {
                    if (media.resolveFrame) media.resolveFrame([frame]);
                    else frame.close();
                },
                error: error => media.rejectFrame?.(error),
            });
            media.decoder.configure({codec: "avc1.42C033", optimizeForLatency: true,
                                     hardwareAcceleration: "prefer-hardware"});
        }
        return new Promise((resolve, reject) => {
            media.resolveFrame = resolve;
            media.rejectFrame = reject;
            media.decoder.decode(new EncodedVideoChunk({type: "key", timestamp: ticket, data: bytes}));
        }).finally(() => { media.resolveFrame = media.rejectFrame = null; });
    }

    // Only acknowledge after the draw. Decode off the UI thread where
    // available, without a timer or animation tick.
    window.showPreviewFrame = async (session, ticket, sharedData) => {
        const media = state.media;
        if (!media || media.session !== session) return;
        const canvas = $("preview");
        let frame, drawn = false;
        try {
            if ($("tab-camera").hidden) return;
            let data = sharedData;
            if (!data) {
                const url = "/preview/" + session + "/" + ticket + (media.nativeDecode ? ".rgba" : ".uvc");
                const response = await fetch(url, {cache: "no-store", signal: media.abort.signal});
                if (!response.ok) throw new Error("UVC " + response.status);
                if (media.nativeDecode) media.jpegResponse = response.headers.get("content-type")?.startsWith("image/jpeg");
                data = await response.arrayBuffer();
            }
            if (state.media !== media) return;
            const bytes = new Uint8Array(data);
            const jpeg = media.nativeDecode ? media.jpegResponse : bytes[0] === 0xff && bytes[1] === 0xd8;
            media.codec = jpeg ? "MJPEG" : "H.264";
            if (jpeg) {
                frame = await createImageBitmap(new Blob([bytes], {type: "image/jpeg"}));
            } else if (!media.nativeDecode) {
                [frame] = await decodeAvc(media, bytes, ticket);
            }
            if (state.media !== media) return;
            const width = frame?.displayWidth || frame?.width || 2160;
            const height = frame?.displayHeight || frame?.height || 1280;
            const resize = canvas.width !== width || canvas.height !== height;
            if (resize) {
                canvas.width = width;
                canvas.height = height;
            }
            const ctx = canvas.getContext("2d", {alpha: false, desynchronized: true});
            if (frame) ctx.drawImage(frame, 0, 0, width, height);
            else ctx.putImageData(new ImageData(new Uint8ClampedArray(data), width, height), 0, 0);
            if (!media.drawn || resize) {
                canvas.hidden = false;
                $("preview-empty").hidden = true;
                fitPreviewVideo();
            }
            media.lastFrame = performance.now();
            media.drawn = drawn = true;
        } catch (error) {
            if (state.media === media && !media.drawn)
                $("preview-empty-text").textContent = tr("UVC preview failed: ") + error.message;
        } finally {
            frame?.close();
            if (state.media === media)
                invoke("host_preview_ready", session, ticket, drawn);
        }
    };

    async function togglePreview() {
        const button = $("preview-toggle");
        if (button.disabled || state.switchingDevice) return;
        button.disabled = true;
        try {
            if (state.media) {
                await stopPreview();
                return;
            }
            let nativeDecode = !canDecodeAvc;
            if (!nativeDecode) {
                try { nativeDecode = !(await VideoDecoder.isConfigSupported({codec:"avc1.42C033"})).supported; }
                catch { nativeDecode = true; }
            }
            const session = await invoke("host_start_uvc", sharedPreview && !nativeDecode);
            if (!session) {
                const diagnostic = await invoke("host_get_state");
                throw new Error(diagnostic?.last_error || "native UVC could not be opened");
            }
            state.media = { session, nativeDecode, abort: new AbortController(), drawn: false, lastFrame: performance.now() };
            $("preview-empty-text").textContent = tr("Waiting for camera frames...");
            button.textContent = tr("Stop preview");
            await invoke("host_preview_ready", session, 0, false);
        } catch (error) {
            await stopPreview();
            report("UVC preview failed: " + error.message);
        } finally {
            button.disabled = false;
        }
    }

    async function toggleRosbag() {
        if (!state.bagRecording) {
            openBagModal();
            return;
        }
        const ok = await invoke("host_stop_bag");
        if (ok) setBagRecording(false);
        else report("Unable to stop rosbag recording");
    }

    async function startRosbag() {
        const name = $("bag-name").value.trim();
        const image = $("bag-image").checked ? 1 : 0;
        const imu = $("bag-imu").checked ? 1 : 0;
        if (!name) {
            setBagError("Enter a file name.");
            return;
        }
        if (!image && !imu) {
            setBagError("Select Images, IMU, or both.");
            return;
        }
        const ok = await invoke("host_start_bag", name, image, imu);
        if (ok) {
            setBagRecording(true, name);
            closeBagModal();
        } else setBagError("Unable to start rosbag recording.");
    }

    function bindTabs() {
        document.querySelectorAll("[data-tab]").forEach((button) => {
            button.addEventListener("click", () => {
                const target = button.dataset.tab;
                document.querySelectorAll("[data-tab]").forEach((tab) => {
                    const selected = tab.dataset.tab === target;
                    tab.classList.toggle("active", selected);
                    tab.setAttribute(
                        "aria-selected",
                        selected ? "true" : "false",
                    );
                });
                document.querySelectorAll(".tab-panel").forEach((panel) => {
                    const active = panel.id === target;
                    panel.classList.toggle("active", active);
                    panel.hidden = !active;
                    if (active) {
                        for (const frame of panel.querySelectorAll("iframe[data-src]")) {
                            frame.src = frame.dataset.src;
                            delete frame.dataset.src;
                        }
                    }
                });
                if (state.media)
                    invoke("host_preview_visible", state.media.session, target === "tab-camera");
                if (target === "tab-camera") {
                    if (state.media) state.media.lastFrame = performance.now();
                    fitPreviewVideo();
                    window.requestDisparity?.();
                }
                if (target === "tab-terminal") {
                    if (typeof window.initTerminal === "function")
                        window.initTerminal();
                    if (typeof window.fitTerminal === "function")
                        window.fitTerminal();
                    if (typeof window.syncTerminalSize === "function")
                        window.syncTerminalSize();
                    if (typeof window.focusTerminal === "function")
                        window.requestAnimationFrame(window.focusTerminal);
                }
            });
        });
    }

    function bindControls() {
        if ($("device-select")) $("device-select").addEventListener("change", onDeviceSelected);
        if ($("device-refresh")) $("device-refresh").addEventListener("click", () => {
            state.devicesKey = "";
            state.devicePollTick = 0;
            refreshState();
        });
        document.addEventListener("visibilitychange", () => {
            if (!document.hidden && state.media) state.media.lastFrame = performance.now();
        });
        $("preview-toggle").addEventListener("click", togglePreview);
        $("imu-output").addEventListener("change", () =>
            invoke("host_set_imu", $("imu-output").checked ? 1 : 0),
        );
        $("fps").addEventListener("change", () =>
            invoke("host_set_fps", Number($("fps").value)),
        );
        $("bag-action").addEventListener("click", toggleRosbag);
        $("bag-dismiss").addEventListener("click", () => {
            state.bagDismissed = true;
            $("bag-status").hidden = true;
        });
        $("bag-close").addEventListener("click", closeBagModal);
        $("bag-cancel").addEventListener("click", closeBagModal);
        $("bag-browse").addEventListener("click", async () => {
            const path = await invoke("host_choose_bag_path", window.CamBoldI18n.language);
            if (path) $("bag-name").value = path;
        });
        $("bag-start").addEventListener("click", startRosbag);
        $("bag-modal").addEventListener("click", (event) => {
            if (event.target.id === "bag-modal") closeBagModal();
        });
        document.addEventListener("keydown", (event) => {
            if (event.key === "Escape") closeBagModal();
        });
    }

    function bindPanelSizes() {
        const layout = document.querySelector("#tab-camera .layout"),
            preview = layout.querySelector(".preview-card"),
            stereo = layout.querySelector(".stereo-card"),
            disparity = stereo.querySelector(".disparity-panel"),
            compact = window.matchMedia("(max-width: 900px)");
        let sizes = {};
        try { sizes = JSON.parse(localStorage.getItem("camera-panel-sizes") || "{}"); } catch (_) {}
        const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));
        function apply() {
            for (const [key, owner, fallback, lo, hi] of [
                ["previewWeight", layout, 1.15, 0.15, 6],
                ["previewHeight", layout, 360, 250, 900],
                ["disparityWeight", stereo, 1.35, 0.15, 6],
            ]) {
                const value = Number(sizes[key]);
                sizes[key] = Number.isFinite(value) ? clamp(value, lo, hi) : fallback;
                owner.style.setProperty("--" + key, sizes[key] + (key === "previewHeight" ? "px" : "fr"));
            }
        }
        apply();
        for (const [id, outer] of [["preview-splitter", true], ["stereo-splitter", false]]) {
            const handle = $(id);
            let drag = null;
            const vertical = () => outer && !compact.matches;
            function update(delta, startSize, available) {
                if (outer && compact.matches) sizes.previewHeight = clamp(startSize + delta, 250, 900);
                else {
                    const min = outer ? 240 : 310, otherMin = outer ? 360 : 155;
                    const size = clamp(startSize + delta, min, Math.max(min, available - otherMin));
                    sizes[outer ? "previewWeight" : "disparityWeight"] = size / Math.max(1, available - size);
                }
                apply();
                handle.setAttribute("aria-valuenow", String(Math.round(
                    outer && compact.matches ? sizes.previewHeight :
                    100 * sizes[outer ? "previewWeight" : "disparityWeight"] /
                    (1 + sizes[outer ? "previewWeight" : "disparityWeight"]))));
            }
            function dimensions() {
                const first = outer ? preview : disparity,
                    second = outer ? stereo : $("cloud-card"),
                    a = first.getBoundingClientRect(), b = second.getBoundingClientRect();
                return vertical() ? [a.width, a.width + b.width] : [a.height, a.height + b.height];
            }
            handle.addEventListener("pointerdown", (event) => {
                if (event.button !== 0) return;
                event.preventDefault();
                const [size, available] = dimensions();
                drag = { pointer: event.pointerId, coordinate: vertical() ? event.clientX : event.clientY, size, available };
                handle.setPointerCapture(event.pointerId);
                document.body.classList.add("resizing-panels");
            });
            handle.addEventListener("pointermove", (event) => {
                if (!drag || event.pointerId !== drag.pointer) return;
                update((vertical() ? event.clientX : event.clientY) - drag.coordinate, drag.size, drag.available);
            });
            function finish() {
                if (!drag) return;
                drag = null;
                document.body.classList.remove("resizing-panels");
                try { localStorage.setItem("camera-panel-sizes", JSON.stringify(sizes)); } catch (_) {}
            }
            handle.addEventListener("lostpointercapture", finish);
            handle.addEventListener("pointerup", finish);
            handle.addEventListener("pointercancel", finish);
            handle.addEventListener("keydown", (event) => {
                const minus = vertical() ? "ArrowLeft" : "ArrowUp",
                    plus = vertical() ? "ArrowRight" : "ArrowDown";
                if (event.key !== minus && event.key !== plus) return;
                event.preventDefault();
                const [size, available] = dimensions();
                update(event.key === minus ? -20 : 20, size, available);
                try { localStorage.setItem("camera-panel-sizes", JSON.stringify(sizes)); } catch (_) {}
            });
            const orientation = () => {
                handle.setAttribute("aria-orientation", vertical() ? "vertical" : "horizontal");
                handle.setAttribute("aria-valuemin", outer && compact.matches ? "250" : "0");
                handle.setAttribute("aria-valuemax", outer && compact.matches ? "900" : "100");
            };
            compact.addEventListener("change", orientation);
            orientation();
        }
    }

    document.addEventListener("DOMContentLoaded", async () => {
        bindTabs();
        bindControls();
        bindPanelSizes();
        const preview = $("preview");
        if (preview) {
            window.addEventListener("resize", fitPreviewVideo);
            if (window.ResizeObserver) {
                state.previewResizeObserver = new ResizeObserver(
                    fitPreviewVideo,
                );
                state.previewResizeObserver.observe(preview.parentElement);
            }
        }
        setBagRecording(false);
        const refresh = async () => {
            try {
                await refreshState();
            } catch (error) {
                report(error && error.message ? error.message : String(error));
            } finally {
                // A delayed native reply must not accumulate polling calls.
                state.refreshTimer = window.setTimeout(refresh, 1000);
            }
        };
        await refresh();
    });
})();
