# 深色/浅色模式切换（Toggle Dark/Light Mode）

通过 Windows 任务栏通知区域（系统托盘）图标一键切换深色模式与浅色模式。非常适合在环境光或屏幕反光变化较大的场景下使用。

![显示通知区域应用图标的截图](screenshot.png)

这是一个开源项目（[MIT 许可证](https://github.com/danielgjackson/toggle-dark-light/blob/master/LICENSE.txt)），仓库地址：

* [github.com/danielgjackson/toggle-dark-light](https://github.com/danielgjackson/toggle-dark-light)


## 安装

1. 从以下地址下载安装包 `toggle.msi`：

    * [Releases](https://github.com/danielgjackson/toggle-dark-light/releases/latest)

2. 双击运行下载的安装包。由于 Windows 可能无法识别该程序，您可能需要点击*更多信息* / *仍要运行*，然后按提示完成安装。

3. 安装完成后程序默认会自动运行，*深色/浅色模式切换*图标将出现在任务栏通知区域（系统托盘）中。它也可能被折叠在 **&#x1431;** 图标后的*任务栏溢出*菜单中（可在*任务栏设置*中调整）。


## 使用

1. 左键单击图标即可立即切换深色/浅色模式。

2. 使用快捷键 <kbd>Win</kbd>+<kbd>Shift</kbd>+<kbd>D</kbd> 切换深色和浅色模式。

3. 右键单击图标打开菜单：

    * *切换深色/浅色模式* - 在深色与浅色模式之间切换（与左键单击相同）。
    * *开机自启* - 切换是否在登录系统时自动运行本程序。
    * *保存调试信息* - 提示将调试信息保存为文本（`.txt`）文件。
    * *关于* - 查看程序相关说明与版本信息。
    * *退出* - 停止程序并移除托盘图标。（若已启用*开机自启*，下次登录时仍会自动启动。）


## 高级用法

您无需安装，也可以直接下载并运行 `toggle.exe`（即作为*便携版应用*使用）。

程序支持命令行参数，可以直接设置模式，并可选择在执行后立即退出而不驻留托盘图标。例如：

* `toggle /TOGGLE /EXIT`
* `toggle /LIGHT /EXIT`
* `toggle /DARK /EXIT`

---

  * [danielgjackson.github.io/toggle-dark-light](https://danielgjackson.github.io/toggle-dark-light)
