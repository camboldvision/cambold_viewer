/* SPDX-License-Identifier: Apache-2.0 */

export function logMessage(entry) {
    const tr = window.CamBoldI18n.t;
    const text = String(entry?.text ?? "");
    let event;
    try {
        event = JSON.parse(text);
    } catch {
        return tr(text);
    }
    if (!event || typeof event !== "object") return "";
    const operation =
        { START: "Start", STOP: "Stop", RESET: "Reset", SAVE_MAP: "Save map" }[event.command] ||
        "Device operation";
    const status = {
        accepted: "Accepted",
        pending: "Pending",
        running: "In progress",
        completed: "Completed",
        succeeded: "Completed",
        failed: "Failed",
    }[event.status];
    const message =
        typeof event.message === "string" ? event.message : "";
    return [status ? `${tr(operation)} · ${tr(status)}` : "", tr(message)]
        .filter(Boolean)
        .join(": ");
}
