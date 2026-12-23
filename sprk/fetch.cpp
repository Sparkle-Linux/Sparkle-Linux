#include <iostream>
#include <curl/curl.h>
#include <cstdio>
#include <string>
#include <fstream>
#include <filesystem>
#include <archive.h>
#include <archive_entry.h>
#include "install.hpp"

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *stream)
{
  size_t written = fwrite(ptr, size, nmemb, (FILE *)stream);
  return written;
}

static int
copy_data(struct archive *ar, struct archive *aw)
{
	int r;
	const void *buff;
	size_t size;
#if ARCHIVE_VERSION_NUMBER >=3000000
	int64_t offset;
#else
	off_t offset;
#endif
	for (;;) {
    r = archive_read_data_block(ar, &buff, &size, &offset);
    if (r == ARCHIVE_EOF)
        return (ARCHIVE_OK);
    if (r != ARCHIVE_OK)
        return (r);
    r = archive_write_data_block(aw, buff, size, offset);
    if (r != ARCHIVE_OK)
        return (r);
}
}

int main(int argc, char *argv[]){
if (argc < 3) {
	std::cout << "Usage -I -R (Install, Remove)";
	return 1;
}
std::string flag = argv[1];
std::string pkg_name = argv[2];
if (flag == "-R") {
    remove_package(pkg_name);
    return 0;
}
else if (flag != "-I") {
    std::cout << "Unknown flag: " << flag << '\n';
    return 1;
}
std::ifstream file("/etc/sprk/mirrorlist.txt");
std::string mirror;
std::filesystem::create_directories("/var/pkg/" + pkg_name);
CURLcode result;
std::string pagefilename = "/var/pkg/" + pkg_name + "/" + pkg_name + ".tar.zst";
while (std::getline (file, mirror))
	{
	if (mirror.empty()) continue;
	CURL *curl;
	curl = curl_easy_init();
  	if(curl) {
   	FILE *pagefile;
	curl_easy_setopt (curl, CURLOPT_URL, (mirror + "/" + pkg_name + ".tar.zst").c_str());
	pagefile = fopen(pagefilename.c_str(), "wb");
	if(pagefile) {
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, pagefile);
		result = curl_easy_perform(curl);
		fclose(pagefile);
	}
	curl_easy_cleanup(curl);
	if (result == CURLE_OK) break;
	}
}

	curl_global_cleanup();

	if (!std::filesystem::exists(pagefilename)) {
    std::cout << "Failed to download package!\n";
    return 1;
}	
	struct archive_entry *entry;
	struct archive *a = archive_read_new();
	struct archive *ext = archive_write_disk_new();
	archive_read_support_format_all(a);
	archive_read_support_filter_all(a);
	archive_write_disk_set_options(ext, ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_FFLAGS);
	if (archive_read_open_filename(a, pagefilename.c_str(), 10240) != ARCHIVE_OK) {
	std::cout << "Ошибка open: " << archive_error_string(a) << '\n';
	}

	for (;;)
	{
		int r = archive_read_next_header(a, &entry);
		if (r == ARCHIVE_EOF) break;
		if (r != ARCHIVE_OK) break;
		std::string full_dest = "/var/pkg/" + pkg_name + "/" + archive_entry_pathname(entry);
		archive_entry_set_pathname(entry, full_dest.c_str());
		archive_write_header(ext, entry);
		copy_data(a, ext);
		archive_write_finish_entry(ext);
	}
	archive_read_close(a);
	archive_read_free(a);
	archive_write_close(ext);
	archive_write_free(ext);
	std::filesystem::remove(pagefilename);
	
	install_package(pkg_name);

	return (int)result;
}
