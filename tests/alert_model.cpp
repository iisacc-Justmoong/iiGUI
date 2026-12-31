#include <iiGUI/AlertModel.h>
#include <limits>
#include <stdexcept>
namespace {void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}}
int main(){
    ii::gui::AlertModel model;auto config=model.configuration();
    config.title="Title";config.message="Description";config.action_text={"Apply","Cancel",""};
    require(model.set_configuration(config)&&model.action_count()==2&&model.description()=="Description", "Alert input was rejected");
    auto compact=model.layout(800,600,17,26);
    require(compact&&compact->frame.width==256&&compact->frame.height==177&&compact->icon.width==44&&
            compact->divider.height==0&&compact->actions[0].height==32,"Compact application alert metrics are missing");
    auto short_window=model.layout(320,220,17,300);
    require(short_window&&short_window->frame.y==24&&short_window->frame.height==172&&
            short_window->actions[0].y>short_window->frame.height,"Long text should scroll within a centered frame");
    auto small=config;small.preferred_width=220;
    require(model.set_configuration(small)&&model.layout(800,600,17,26)->frame.width==220,
            "The implicit minimum prevented a compact requested width");
    // Keep exercising explicitly supplied legacy metrics, including nonzero separators.
    config.preferred_width=500;config.content_top=46;config.content_bottom=36;config.text_padding=24;
    config.icon_spacing=28;config.text_spacing=14;config.icon_extent=86;
    config.metrics={24,14,56,44,18,18,12,28,32,.4,1};
    require(model.set_configuration(config),"Explicit legacy metrics were rejected");
    auto layout=model.layout(800,600,26,26);
    require(layout&&layout->frame.width==500&&layout->frame.height==379&&layout->actions[0].x==257&&
            layout->actions[1].width==219&&layout->actions[0].y==291&&layout->actions[1].y==291&&
            layout->divider.x==24&&layout->divider.y==262&&layout->divider.width==452&&layout->divider.height==1,
            "The Figma divider must precede the two alert actions");
    config.border_width=0;
    require(model.set_configuration(config),"Alert rejected a borderless card");
    layout=model.layout(800,600,26,26);
    require(layout&&layout->frame.height==379&&layout->divider.height==1,
            "The card border incorrectly controlled the divider");
    config.metrics.action_horizontal_inset=40;config.metrics.action_gap=10;
    require(model.set_configuration(config),"Alert rejected caller-supplied metrics");
    layout=model.layout(800,600,26,26);
    require(layout&&layout->actions[1].x==40&&layout->actions[1].width==205&&layout->actions[0].x==255,
            "Alert ignored caller-supplied metrics");
    auto previous=model.configuration();config.metrics.action_gap=-1;
    require(!model.set_configuration(config)&&model.configuration()==previous,"Invalid metrics replaced a valid alert");
    config=previous;config.action_count=3;config.secondary_destructive=false;
    require(model.set_configuration(config)&&!model.action(1).destructive&&!model.action(3).visible,
            "Alert action policy was not preserved");
    layout=model.layout(800,600,26,26);
    require(layout&&layout->frame.height==479&&layout->divider.x==0&&layout->divider.width==500&&
            layout->actions[0].y==281&&layout->actions[2].y==417,
            "The three-action divider and buttons do not match Figma");
    require(!model.layout(-1,400,20,20)&&!model.layout(400,400,std::numeric_limits<double>::infinity(),20),
            "Invalid alert measurements were accepted");
}
