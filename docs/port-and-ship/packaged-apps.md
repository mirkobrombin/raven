---
title: "Packaged apps, UWP and the Windows Runtime"
order: 2
description: "Install MSIX packages, run apps of the Windows Runtime with their package identity, and know which Windows Runtime classes Raven provides today."
covers: ["native/nt/msix.cpp", "native/nt/msix.h", "native/guest/raven-deployment", "native/guest/raven-appx", "native/guest/raven-twinapi", "native/guest/raven-winrt", "native/guest/raven-coremessaging", "native/guest/raven-dism/appx.c"]
---
Windows applications are increasingly shipped as MSIX packages and written against the Windows Runtime: UWP apps, packaged desktop apps, and desktop apps that use Windows Runtime classes such as file pickers, toasts or dispatcher queues. Raven installs those packages and gives their apps the identity and the classes they expect.

> [!IMPORTANT]
> XAML interfaces, both `Windows.UI.Xaml` of UWP and WinUI 3, are being brought up and do not show their windows yet. Apps that draw their own view with Direct3D or Direct2D on a `CoreWindow` run today.

## Install a package

A package is installed the ways Windows installs it:

- by a program, through `Windows.Management.Deployment.PackageManager.AddPackageAsync`, as installers of packaged apps do;
- with DISM, for every user, its dependencies first:

```sh
build/native/raven --run-process --execution=native build/native/dism.exe -- \
  /Online /Add-ProvisionedAppxPackage /PackagePath:Z:\path\to\App.msix \
  /DependencyPackagePath:Z:\path\to\Framework.appx
```

The package's signature, its manifest and its payload are checked against its block map before anything is published. The files go to `C:\Program Files\WindowsApps\<full name>`, as on Windows; a framework package serves the packages that depend on it and has no app of its own.

## Run an app

An app is known by its application user model ID (`<family name>!<app id>`). A program starts it as on Windows, through `ShellExecute` with `shell:AppsFolder\<AUMID>`, and an address of a protocol a package declares starts the app that declares it, which receives the address as its activation.

The app's process carries its **package identity**: `GetCurrentPackageId`, `GetCurrentPackageInfo` and the Windows Runtime's `Package.Current` answer with its package, and its libraries are looked for in its package graph first: its own package, then each package its manifest depends on, in order.

## The Windows Runtime in Raven

Raven's own libraries provide the classes apps use most. Each is built from Raven's sources and runs inside the app.

| Area | Classes |
| --- | --- |
| App model | `CoreApplication`, `CoreApplicationView`, `CoreWindow` as a window of your desktop, `ApplicationView` and its title bar |
| Threads | `DispatcherQueue` and its controller, `CreateDispatcherQueueController` for desktop programs, thread pools and timers |
| Storage | `StorageFile`, `StorageFolder`, `ApplicationData` with local and roaming settings, `FileRandomAccessStream`, `InMemoryRandomAccessStream`, `StorageApplicationPermissions` |
| Pickers | `FileOpenPicker`, `FileSavePicker`, `FolderPicker`, shown with the same file dialog as desktop programs, which grants the app what you pick |
| Notifications | `ToastNotificationManager`: a toast becomes a notification of your Linux desktop |
| Launching | `Launcher`: files, folders and addresses open with the program that handles them |
| Resources | `ResourceLoader`, over the package's `resources.pri`, in your languages |
| Data | JSON, XML, `PropertyValue` and collections, calendars, the clipboard, drag and drop |

## Packages without the Store

Raven has no Microsoft Store. An app that needs Store purchases or a Microsoft account sign-in will not get them. Ship your app as an MSIX package or as a classic installer, and test both paths described in [Port and ship](/docs/port-and-ship/).

## Where to read

| Path | What it holds |
| --- | --- |
| `native/nt/msix.cpp` | Installed packages, identity, activation by AUMID and by protocol |
| `native/guest/raven-deployment/` | `PackageManager` and installation |
| `native/guest/raven-appx/` | The packaging API: reading `.appx`, `.msix` and bundles |
| `native/guest/raven-twinapi/` | Most Windows Runtime classes |
| `native/guest/raven-coremessaging/` | Dispatcher queues |
