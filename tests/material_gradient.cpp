#include <iiGUI/MaterialGradient.h>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class T>T take(ii::core::Result<T> value){if(!value)throw std::runtime_error(value.error().message);return std::move(*value);}
struct Color{double red=.2,green=.4,blue=.8,alpha=1;};
struct Weights{double primary=.4,edge=.1,alpha=.5;};
struct Material {
    Color color;std::uint64_t revision=0;mutable std::size_t weights_calls=0,alpha_calls=0;
    std::array<double,3> edge{1,.276,.276};
    struct Style{double intense_opacity=1,faint_opacity=1;};
    Style resolved()const{return {};};Color displayed_primary()const{return color;}
    double gradient_alpha(double,double,double,double)const{++alpha_calls;return .5;}
    Weights gradient_weights(double,double,double,double)const{++weights_calls;return {};}
};
struct Policy{using Material=::Material;inline static constexpr std::array<double,3> edge_rgb{.1,.5,1};
    static std::uint64_t geometry_revision(const Material& value){return value.revision;}};
struct GroupPolicy final:Policy{static constexpr double group_opacity=.15;};
// An injected policy can choose an edge for each material independently.
struct DynamicPolicy{using Material=::Material;
    static std::array<double,3> edge_color(const Material& value){return value.edge;}
    static std::uint64_t geometry_revision(const Material& value){return value.revision;}};
}
int main(){
    ii::gui::BasicMaterialGradient<Policy> cache;Material material;
    auto a=take(cache.render(material,20,10,1));require(a&&a->width()==20&&a->height()==10,"Mask size changed");
    auto calls=material.alpha_calls;require(take(cache.render(material,20,10,1))==a&&material.alpha_calls==calls,"Unchanged mask was rerendered");
    auto first=take(cache.render_colored(material,20,10,1));calls=material.weights_calls;
    require(first&&take(cache.render_colored(material,20,10,1))==first&&material.weights_calls==calls,"Colored cache missed");
    // Only alpha changes after the radial fields have been composited.
    ii::gui::BasicMaterialGradient<GroupPolicy> grouped;
    Material separate;
    const auto panel=take(grouped.render_colored(separate,20,10,1));
    const auto mask=take(grouped.render(separate,20,10,1));
    require(panel->rgba()[3]==19&&mask->rgba()[3]==19&&first->rgba()[3]==128&&
            panel->rgba()[0]==first->rgba()[0]&&panel->rgba()[1]==first->rgba()[1]&&
            panel->rgba()[2]==first->rgba()[2],"Gradient group changed RGB or ignored its alpha");
    material.color.red=.6;auto second=take(cache.render_colored(material,20,10,1));
    require(second!=first&&material.weights_calls==calls,"Accent change recomputed gradient geometry");
    ++material.revision;auto revised=take(cache.render_colored(material,20,10,1));
    require(revised!=second&&material.weights_calls>calls,"Changed gradient source reused stale geometry");
    auto padded=take(cache.render_colored(material,20,10,2,2,1));require(padded&&padded->width()==48&&padded->height()==24,"Padded scale changed");
    require(!cache.render(material,20,10,0)&&!cache.render_colored(material,20,10,1,-1,0),"Invalid raster input accepted");
    Material themed;themed.color={.9,.3,.3,1};
    ii::gui::BasicMaterialGradient<DynamicPolicy> themedCache;
    const auto red=take(themedCache.render_colored(themed,20,10,1));
    const auto rgba=red->rgba();
    require(rgba[0]>rgba[1]&&std::abs(int(rgba[1])-int(rgba[2]))<=1,
            "Dynamic red material retained a blue edge");
    const auto geometryCalls=themed.weights_calls;
    themed.edge={.2,.7,.3};
    const auto changedEdge=take(themedCache.render_colored(themed,20,10,1));
    require(changedEdge!=red&&changedEdge->rgba()[1]>rgba[1]&&themed.weights_calls==geometryCalls,
            "Changing only the edge color did not recolor while reusing geometry");
    themed.edge[0]=-1;
    require(!themedCache.render_colored(themed,20,10,1),"Invalid dynamic edge color was accepted");
    themed.edge={.2,.7,.3};
    require(take(themedCache.render_colored(themed,20,10,1))==changedEdge,
            "An invalid edge color discarded the last valid cache");
    material.color.alpha=0;require(!take(cache.render_colored(material,20,10,1)),"Transparent accent produced image");
    require(ii::gui::BasicMaterialGradient<Policy>::blur_padding(100,50,0)==std::pair{0.,0.},"Blur padding changed");
}
