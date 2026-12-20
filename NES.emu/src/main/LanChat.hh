#pragma once

/* 聊天按钮回调的注册函数：声明放在普通头文件（供 system 模块的全局模块片段使用），
   定义在普通编译单元 EmuMenuViews.cc 里。若声明写在 system 模块接口里，定义会被
   要求归属 system 模块，导致链接时 undefined symbol（带 @system 后缀）。 */

namespace EmuEx
{

class EmuApp;
void initLanChat(EmuApp &app);
void shutdownLanRoom(EmuApp &app); // 关闭联机房间并恢复 pause 相关默认值

}
