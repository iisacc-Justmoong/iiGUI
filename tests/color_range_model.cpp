#include <iiGUI/ColorRangeModel.h>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
void check(bool value,const char* message) {if (!value) throw std::runtime_error(message);}
bool near(double a,double b) {return std::abs(a-b)<1e-9;}
}

int main() {
    using namespace ii::gui;
    ColorRangeModel model;auto value=model.configuration();
    check(ColorRangeModel::validate(value) && model.set_configuration(value),"Default range invalid");
    const auto positions=model.positions(376);check(bool(positions),"Range positions unavailable");
    check(near((*positions)[0],308) && near((*positions)[1],338) && near((*positions)[2],38) && near((*positions)[3],68),
          "Boundaries did not wrap around red");
    check(model.hit(338,376)==ColorRangePart::inner_start && model.hit(180,376)==ColorRangePart::center,
          "Pointer did not resolve a marker or the whole interval");
    check(model.set(ColorRangePart::inner_start,-100) && model.value(ColorRangePart::inner_start)==-60,
          "Inner start crossed outer start");
    check(model.set(ColorRangePart::outer_end,-100) && model.value(ColorRangePart::outer_end)==30,
          "Outer end crossed inner end");
    check(model.set(ColorRangePart::center,-10) && model.value(ColorRangePart::center)==350 &&
          model.set(ColorRangePart::center,370) && model.value(ColorRangePart::center)==10,
          "Center rotation failed to wrap");
    const auto previous=model.configuration();value=previous;value.inner_start=std::numeric_limits<double>::quiet_NaN();
    check(!model.set_configuration(value) && model.configuration()==previous,"Nonfinite input replaced valid range");
    value=previous;value.outer_start=value.inner_end+1;
    check(!model.set_configuration(value) && model.configuration()==previous,"Unordered boundaries were accepted");
    value=previous;value.width=16;check(!model.set_configuration(value),"Invalid geometry was accepted");
    check(!model.positions(std::numeric_limits<double>::infinity()),"Invalid allocated width was accepted");
}
