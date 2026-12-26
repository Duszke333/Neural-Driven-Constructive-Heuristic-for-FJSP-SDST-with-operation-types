#pragma once
#include <concepts>

namespace chof {
    /**
     * @brief Interface for a parameterized assessment function that scores a float input vector.
     */
    template<typename T>
    concept AssessmentFunctionConcept = requires(T t, const double *params, const float *input, int n)
    {
        typename T::ConfigType;
        { t.getParamsSize() } -> std::same_as<int>;
        { t.setParams(params, n) } -> std::same_as<void>;
        { t.getInputsSize() } -> std::same_as<int>;
        { t(input, n) } -> std::same_as<float>;
    };
}
