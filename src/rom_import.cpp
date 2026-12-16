// Local ROM import only. ZIP bytes are never written under archive-supplied names.
#include "rom_import.hpp"
#include "native_assets.hpp"
#include "host_cache_file.hpp"
#include <cstring>
#include <iomanip>
#include <memory>
#include <sstream>
#include <vector>
#define MINIZ_NO_ARCHIVE_WRITING_APIS
#define MINIZ_USE_UNALIGNED_LOADS_AND_STORES 0
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../third_party/miniz/miniz.c"
#include "rom_import_spec.hpp"
#ifdef _WIN32
#include <commdlg.h>
#endif
namespace rom_import {
namespace {
struct Chip {std::string name,digest;std::vector<uint8_t> bytes;};
std::vector<Chip> read_archive(const std::filesystem::path& path){
 auto data=host_cache::read(path,128*1024*1024);mz_zip_archive zip{};
 if(data.empty()||!mz_zip_reader_init_mem(&zip,data.data(),data.size(),0))throw std::runtime_error("Cannot read ROM ZIP archive");
 struct End {mz_zip_archive* zip;~End(){mz_zip_reader_end(zip);}}end{&zip};
 const auto count=mz_zip_reader_get_num_files(&zip);if(count>256)throw std::runtime_error("ROM ZIP has too many members");
 uint64_t total=0;std::vector<Chip> chips;
 for(mz_uint i=0;i<count;++i){
  mz_zip_archive_file_stat stat{};if(!mz_zip_reader_file_stat(&zip,i,&stat))throw std::runtime_error("Invalid ROM ZIP member");
  if(stat.m_is_directory)continue;
  total+=stat.m_uncomp_size;if(stat.m_uncomp_size>32*1024*1024||total>128*1024*1024)throw std::runtime_error("ROM archive exceeds size limit");
  std::vector<uint8_t> bytes(size_t(stat.m_uncomp_size));
  if(!mz_zip_reader_extract_to_mem(&zip,i,bytes.data(),bytes.size(),0))throw std::runtime_error("ROM ZIP checksum/decompression failed");
  chips.push_back({std::filesystem::path(stat.m_filename).filename().string(),host_cache::digest(bytes),std::move(bytes)});
 }
 return chips;
}
std::vector<uint8_t> resolve(const std::vector<Chip>& chips,const RomChipSpec& spec){
 for(const auto& chip:chips)if(chip.bytes.size()==spec.size&&chip.digest==spec.sha256)return chip.bytes;
 const std::string name=spec.name;const auto suffix=name.substr(name.find_last_of('.')+1);
 if(suffix=="u18"||suffix=="u19"){
  const std::string a="exotica."+suffix,b="exotica.u"+std::to_string(std::stoi(suffix.substr(1))+2);const Chip* first=nullptr;const Chip* second=nullptr;
  for(const auto& chip:chips){if(chip.name==a)first=&chip;if(chip.name==b)second=&chip;}
  if(first&&second){auto bytes=first->bytes;bytes.insert(bytes.end(),second->bytes.begin(),second->bytes.end());if(bytes.size()==spec.size&&host_cache::digest(bytes)==spec.sha256)return bytes;}
 }
 throw std::runtime_error("Missing or invalid ROM chip: "+name+". Supply the Cruis'n Exotica 2.4 ROM ZIP.");
}
bool valid(const std::filesystem::path& path){try{verify_native_assets(path);return true;}catch(...){return false;}}
}
void import_archive(const std::filesystem::path& path,const std::filesystem::path& output){
 const auto chips=read_archive(path);std::vector<std::pair<std::string,std::vector<uint8_t>>> assets;
 for(const auto& region:rom_regions){
  std::vector<uint8_t> bytes(region.size,region.fill);
  for(size_t i=0;i<region.count;++i){const auto& c=region.chips[i];const auto chip=resolve(chips,c);const uint64_t end=uint64_t(c.offset)+(c.interleaved?uint64_t(c.size)*2-2:c.size);if(end>bytes.size()||(c.interleaved&&(c.size%2)))throw std::runtime_error("Invalid ROM reconstruction bounds");
   if(c.interleaved){for(size_t n=0;n<chip.size();n+=2){const size_t to=c.offset+2*n;bytes[to]=chip[n];bytes[to+1]=chip[n+1];}}
   else std::copy(chip.begin(),chip.end(),bytes.begin()+c.offset);
  }
  assets.emplace_back(std::string(region.name)+".bin",std::move(bytes));
 }
 const auto main=std::find_if(assets.begin(),assets.end(),[](const auto& a){return a.first=="maindata.bin";});
 std::vector<uint8_t> reset(main->second.begin(),main->second.begin()+1048576);const auto vector=host_cache::read32(reset,0)<<1;for(unsigned n=0;n<4;++n)reset[n]=uint8_t(vector>>(8*n));assets.emplace_back("reset_ram.bin",std::move(reset));
 // Validate the full reconstruction before committing any local region.
 for(const auto& expected:native_asset_manifest){const auto asset=std::find_if(assets.begin(),assets.end(),[&](const auto& a){return a.first==expected.name;});if(asset==assets.end()||asset->second.size()!=expected.bytes||host_cache::digest(asset->second)!=expected.sha256)throw std::runtime_error("ROM reconstruction does not match supported revision");}
 for(const auto& [name,bytes]:assets)if(!host_cache::write(output/name,bytes))throw std::runtime_error("Cannot write local ROM assets; check disk space and folder permissions");
 verify_native_assets(output);
 std::ofstream report(output/"import.json");report<<"{\"schema\":1,\"revision\":\"2.4\",\"source_sha256\":"<<std::quoted(AssetSha256::file(path))<<",\"validated\":true,\"asset_count\":4,\"downloads\":false}\n";
}
std::filesystem::path ensure_assets(const std::filesystem::path& directory){
 const auto assets=directory/"regions";if(valid(assets))return assets;
 if(const char* supplied=std::getenv("CRUISN_ROM_PATH")){import_archive(std::filesystem::u8path(supplied),assets);return assets;}
#ifdef _WIN32
 for(;;){
  wchar_t filename[32768]{};OPENFILENAMEW dialog{};dialog.lStructSize=sizeof(dialog);dialog.lpstrFile=filename;dialog.nMaxFile=std::size(filename);dialog.lpstrFilter=L"ROM ZIP archives\0*.zip\0All files\0*.*\0\0";dialog.lpstrTitle=L"First run: select your Cruis'n Exotica 2.4 ROM ZIP";dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
  if(!GetOpenFileNameW(&dialog))throw std::runtime_error("ROM setup cancelled. A valid user ROM is required to play.");
  try{import_archive(filename,assets);return assets;}catch(const std::exception& e){MessageBoxA(nullptr,e.what(),"ROM verification failed",MB_OK|MB_ICONERROR);}
 }
#else
 throw std::runtime_error("User ROM required: run tools/import_user_rom.py or set CRUISN_ROM_PATH to your ZIP.");
#endif
}
}
