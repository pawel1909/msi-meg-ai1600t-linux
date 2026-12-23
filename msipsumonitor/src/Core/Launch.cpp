#include "Core/Launch.h"

#include <algorithm>
#include <cctype>

namespace
{
constexpr std::string_view Scheme = "msipsumonitor:";

bool StartsWithScheme(std::string_view text)
{
    if (text.size() < Scheme.size())
        return false;
    for (std::size_t index = 0; index < Scheme.size(); ++index)
        if (std::tolower(static_cast<unsigned char>(text[index])) != Scheme[index])
            return false;
    return true;
}

bool IsViewName(std::string_view name)
{
    return !name.empty() && name.size() <= 24 &&
           std::all_of(name.begin(), name.end(), [](char character) {
               return (character >= 'a' && character <= 'z') || character == '-';
           });
}
} // namespace

bool IsLaunchUrl(std::string_view argument)
{
    return StartsWithScheme(argument);
}

LaunchRequest ParseLaunchUrl(std::string_view url)
{
    LaunchRequest request;
    if (!StartsWithScheme(url))
        return request;
    request.isUrl = true;
    std::string_view rest = url.substr(Scheme.size());
    if (rest.substr(0, 2) == "//")
        rest.remove_prefix(2);
    // The query and fragment are not used.
    rest = rest.substr(0, rest.find_first_of("?#"));
    while (!rest.empty() && rest.back() == '/')
        rest.remove_suffix(1);
    if (rest.empty() || rest == "launch")
        return request;
    if (rest.substr(0, 5) == "view/" && IsViewName(rest.substr(5)))
    {
        request.view = std::string(rest.substr(5));
        return request;
    }
    request.warning = "unsupported URL " + std::string(url.substr(0, 200)) +
                      "; expected msipsumonitor://launch or msipsumonitor://view/<name>";
    return request;
}

std::string LaunchMessage(const std::string& view)
{
    return view.empty() ? std::string("show") : "view " + view;
}
