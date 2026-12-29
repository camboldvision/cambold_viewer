/*
Copyright (C) Microsoft Corporation. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

   * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.
   * Redistributions in binary form must reproduce the above
copyright notice, this list of conditions and the following disclaimer
in the documentation and/or other materials provided with the
distribution.
   * The name of Microsoft Corporation, or the names of its contributors
may not be used to endorse or promote products derived from this
software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

// Subset of Microsoft.Web.WebView2 1.0.1901.177, build/native/include/WebView2.h.
// CHOC already declares the base interfaces. Preserve the inherited method
// order. Unused event handler pointers and enums follow CHOC's void* / int
// convention so the application needs no separately installed Windows SDK
// extension. The only buffer access requested by the viewer is read-only.
#pragma once

MIDL_INTERFACE("B747A495-0C6F-449E-97B8-2F81E9D6AB43")
ICoreWebView2SharedBuffer : public IUnknown
{
public:
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Buffer(BYTE**) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenStream(IStream**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_FileMappingHandle(HANDLE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

MIDL_INTERFACE("F503DB9B-739F-48DD-B151-FDFCF253F54E")
ICoreWebView2Environment12 : public ICoreWebView2Environment
{
public:
    virtual HRESULT STDMETHODCALLTYPE CreateWebResourceRequest(LPCWSTR, LPCWSTR, IStream*, LPCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2CompositionController(HWND, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2PointerInfo(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAutomationProviderForWindow(HWND, IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_BrowserProcessExited(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_BrowserProcessExited(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreatePrintSettings(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_UserDataFolder(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ProcessInfosChanged(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ProcessInfosChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessInfos(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateContextMenuItem(LPCWSTR, IStream*, int, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2ControllerOptions(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2ControllerWithOptions(HWND, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2CompositionControllerWithOptions(HWND, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_FailureReportFolderPath(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSharedBuffer(UINT64, ICoreWebView2SharedBuffer**) = 0;
};

MIDL_INTERFACE("702E75D4-FD44-434D-9D70-1A68A6B1192A")
ICoreWebView2_17 : public ICoreWebView2
{
public:
    virtual HRESULT STDMETHODCALLTYPE add_WebResourceResponseReceived(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WebResourceResponseReceived(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE NavigateWithWebResourceRequest(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DOMContentLoaded(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DOMContentLoaded(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CookieManager(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Environment(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE TrySuspend(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Resume() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsSuspended(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetVirtualHostNameToFolderMapping(LPCWSTR, LPCWSTR, int) = 0;
    virtual HRESULT STDMETHODCALLTYPE ClearVirtualHostNameToFolderMapping(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameCreated(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameCreated(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DownloadStarting(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DownloadStarting(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ClientCertificateRequested(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ClientCertificateRequested(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenTaskManagerWindow() = 0;
    virtual HRESULT STDMETHODCALLTYPE PrintToPdf(LPCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_IsMutedChanged(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_IsMutedChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsMuted(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsMuted(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_IsDocumentPlayingAudioChanged(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_IsDocumentPlayingAudioChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsDocumentPlayingAudio(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_IsDefaultDownloadDialogOpenChanged(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_IsDefaultDownloadDialogOpenChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsDefaultDownloadDialogOpen(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenDefaultDownloadDialog() = 0;
    virtual HRESULT STDMETHODCALLTYPE CloseDefaultDownloadDialog() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DefaultDownloadDialogCornerAlignment(int*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DefaultDownloadDialogCornerAlignment(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DefaultDownloadDialogMargin(POINT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DefaultDownloadDialogMargin(POINT) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_BasicAuthenticationRequested(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_BasicAuthenticationRequested(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE CallDevToolsProtocolMethodForSession(LPCWSTR, LPCWSTR, LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ContextMenuRequested(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ContextMenuRequested(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_StatusBarTextChanged(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_StatusBarTextChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_StatusBarText(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Profile(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ServerCertificateErrorDetected(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ServerCertificateErrorDetected(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE ClearServerCertificateErrorActions(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FaviconChanged(void*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FaviconChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_FaviconUri(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFavicon(int, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Print(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShowPrintUI(int) = 0;
    virtual HRESULT STDMETHODCALLTYPE PrintToPdfStream(void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostSharedBufferToScript(ICoreWebView2SharedBuffer*, int, LPCWSTR) = 0;
};
