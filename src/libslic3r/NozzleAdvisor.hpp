#pragma once

#include <functional>
#include <vector>

#include "ExPolygon.hpp"
#include "ObjectID.hpp"
#include "Slicing.hpp"

// Finds out where a print would profit from another nozzle of a tool changer. The advisor only describes the change.
// How much time it saves is measured by slicing the changed model, because flow limits, tool changes and the prime
// tower decide about it far more than the size of the nozzle.
namespace Slic3r {

class DynamicPrintConfig;
class Model;
class ModelObject;
class PrintObject;

// The cross sections of an object, copied from a sliced Print, so that they can be examined while the Print changes.
struct ObjectCrossSections
{
    struct Section
    {
        double     bottom { 0. }; // above the bottom of the object
        double     top { 0. };
        ExPolygons islands;
    };

    ObjectID             object_id;
    std::vector<Section> sections; // from the bottom to the top
};

ObjectCrossSections object_cross_sections(const PrintObject &object);

// Details which a nozzle can only print coarsely.
struct FineDetails
{
    // Heights above the bottom of the object, with a margin, from the bottom to the top.
    std::vector<t_layer_height_range> ranges;
    // Width of the narrowest line, gap or hole in mm.
    double                            narrowest { 0. };

    bool   empty() const { return ranges.empty(); }
    double height() const;
};

// How fine a detail is depends on its width and not on its area: lettering is made of lines a few tenths of a millimeter
// wide, however long they are. These are the details looked for:
// - lines and gaps too narrow for two lines of the nozzle next to each other, unless they are long and straight like a
//   thin wall, which a single line prints well,
// - holes a few lines wide,
// - round holes through the side of the object, such as screw holes of a hinge, which need enough layers to become round.
FineDetails find_fine_details(const ObjectCrossSections &object, double nozzle_diameter, const std::function<void()> &throw_if_canceled = []() {});

// A change of the nozzles which the objects of a plate are printed with.
struct NozzleProposal
{
    enum class Kind {
        // Print the sparse infill with a larger nozzle.
        CoarseInfill,
        // Print the objects with a larger nozzle, but keep the current one for the details too fine for it.
        CoarseObjects,
        // Print the fine details with a smaller nozzle.
        FineDetails,
    };

    struct ObjectChange
    {
        ObjectID                          object_id;
        std::vector<t_layer_height_range> detail_ranges;
    };

    Kind                      kind { Kind::CoarseInfill };
    double                    nozzle_diameter { 0. };
    // One based filament slots, which are also the tools: the one the proposal brings in, and the one printing the details.
    int                       filament { 0 };
    int                       detail_filament { 0 };
    double                    detail_layer_height { 0. };
    std::vector<ObjectChange> objects;

    // Writes the change to the settings of the objects.
    void apply_to(Model &model) const;
};

// Whether the advisor may change the nozzles of an object. Height ranges, variable layer heights, painted filaments and
// parts with a filament of their own are a choice of the user that a proposal must not overrule.
bool nozzle_advice_possible(const ModelObject &object);

// The layer height for details: the layer height of the print divided so that it comes close to half the nozzle diameter,
// which keeps all the layers on one grid. 0 if the nozzle cannot print any such height.
double detail_layer_height(double layer_height, double nozzle_diameter, double min_layer_height, double max_layer_height);

// Extends the ranges to the layers of the rest of the object, so that no thin layer is left between them.
// `first_layer_allowed` is false if the nozzle of the details cannot print the first layer.
std::vector<t_layer_height_range> align_detail_ranges(const std::vector<t_layer_height_range> &ranges, double object_height, double first_layer_height,
                                                      double layer_height, bool first_layer_allowed);

} // namespace Slic3r
