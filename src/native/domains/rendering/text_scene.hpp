#pragma once
#include "text_scene_system.hpp"
namespace hud {
inline HRESULT prepareObjectText(SceneObject& object,std::wstring& error,bool recoverMissing=false,bool resizePivot=false) {
    return TextSystem::prepareObjectText(object,error,recoverMissing,resizePivot);
}
inline std::optional<BoundsRect> textPaintBounds(const SceneObject& object,double rasterScale=1,bool includeShadow=true) {
    return TextSystem::textPaintBounds(object,rasterScale,includeShadow);
}
inline std::optional<Geometry> textVisualGeometry(const SceneObject& object,const Object& displayWorld,
    const Screen& screen,double baseScale=0) {
    return TextSystem::textVisualGeometry(object,displayWorld,screen,baseScale);
}
inline std::optional<RenderItem> textRenderItem(const SceneObject& object,const Object& displayWorld,
    const Screen& screen,float opacity=1.0f,double baseScale=0) {
    return TextSystem::textRenderItem(object,displayWorld,screen,opacity,baseScale);
}
}
