#include "install.hpp"
#include <filesystem>
#include <iostream>
#include <cstdlib>

void install_package(const std::string& pkg_name)
	{
		std::filesystem::path pkg_dir = "/var/pkg/" + pkg_name;
		for (const auto& entry : std::filesystem::recursive_directory_iterator(pkg_dir)){
			auto rel = std::filesystem::relative(entry.path(), pkg_dir);
			if (rel == ".POST_INSTALL") continue;
			auto target = std::filesystem::path("/") / rel;
			if (entry.is_directory())
				std::filesystem::create_directories(target);
			else if (entry.is_regular_file() || entry.is_symlink())
			{
				std::filesystem::remove(target);
				std::filesystem::create_symlink(entry.path(), target);
			}
			auto hook = pkg_dir / ".POST_INSTALL";
			if (std::filesystem::exists(hook))
				std::system(("sh " + hook.string()).c_str());
		}
	}
void remove_package(const std::string& pkg_name)
	{
		std::filesystem::path pkg_dir = "/var/pkg/" + pkg_name;
		if (!std::filesystem::exists(pkg_dir))
		{
 		       	std::cout << "Package not installed!\n";
		        return;
    		}
		
    for (const auto& entry : std::filesystem::recursive_directory_iterator(pkg_dir))
    {
        if (entry.is_regular_file() || entry.is_symlink())
        {
            auto rel = std::filesystem::relative(entry.path(), pkg_dir);
            auto target = std::filesystem::path("/") / rel;
            if (std::filesystem::is_symlink(target))
                std::filesystem::remove(target);
        }
    }

    std::filesystem::remove_all(pkg_dir);
    std::cout << "Removed " << pkg_name << '\n';
}

