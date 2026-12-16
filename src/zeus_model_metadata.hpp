#pragma once
#include <cstdint>
// Submission metadata only; all production graphics calculations stay on GPU.
struct ZeusModelMetadata {uint32_t word_offset=0,word_count=0,quad_words=0;};
inline thread_local ZeusModelMetadata zeus_model_metadata;
struct ZeusModelScope {
 ZeusModelMetadata previous=zeus_model_metadata;
 ZeusModelScope(uint32_t offset,uint32_t count,uint32_t quad){zeus_model_metadata={offset,count,quad};}
 ~ZeusModelScope(){zeus_model_metadata=previous;}
};
