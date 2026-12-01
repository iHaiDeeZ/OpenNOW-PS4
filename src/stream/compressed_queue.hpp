// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <utility>
namespace opennow::video {
// Caller serializes operations. take() swaps a spare allocation into the ring:
// the returned bytes remain owned by the decoder until its next take(), even
// when the producer fills or clears the queue in the meantime.
class CompressedQueue {
public:
 CompressedQueue()=default;
 CompressedQueue(const CompressedQueue&)=delete;
 CompressedQueue& operator=(const CompressedQueue&)=delete;
 struct Unit {const std::uint8_t* data=nullptr;std::size_t size=0;std::uint64_t received=0;};
 ~CompressedQueue(){close();}
 bool open(unsigned capacity,std::size_t limit,std::size_t padding){
  close();if(!capacity||capacity>buffers_.size()||!limit||padding>SIZE_MAX-limit)return false;
  capacity_=capacity;limit_=limit;padding_=padding;
  const std::size_t initial=limit_<initialBytes?limit_:initialBytes;
  for(unsigned i=0;i<capacity_;++i){buffers_[i]=static_cast<std::uint8_t*>(std::malloc(initial+padding_));if(!buffers_[i]){close();return false;}capacities_[i]=initial;}
  spare_=static_cast<std::uint8_t*>(std::malloc(initial+padding_));if(!spare_){close();return false;}spareCapacity_=initial;return true;
 }
 void close(){for(auto& b:buffers_){std::free(b);b=nullptr;}capacities_={};std::free(spare_);spare_=nullptr;spareCapacity_=0;capacity_=0;clear();}
 void clear(){head_=count_=0;}
 unsigned size() const{return count_;}
 bool full() const{return capacity_&&count_==capacity_;}
 // On overflow, discard only the prefix superseded by the newest keyframe.
 // Keep every subsequent delta: dropping one would break its reference chain.
 // A new incoming keyframe supersedes the whole queue. Zero means there is
 // no safe prefix to discard, so the caller still needs normal loss recovery.
 unsigned discardBeforeKeyframe(bool incomingKeyframe){
  unsigned discarded=incomingKeyframe?count_:0;
  if(!incomingKeyframe)for(unsigned i=1;i<count_;++i)
   if(keyframes_[(head_+i)%capacity_])discarded=i;
  if(discarded){head_=(head_+discarded)%capacity_;count_-=discarded;}
  return discarded;
 }
 bool push(const std::uint8_t* data,std::size_t size,std::uint64_t received,bool keyframe=false){
  if(!capacity_||full()||!data||!size||size>limit_)return false;
  const auto slot=(head_+count_)%capacity_;
  if(size>capacities_[slot]) {
   std::size_t grown=capacities_[slot]*2;if(grown<size)grown=size;if(grown>limit_)grown=limit_;
   auto* bigger=static_cast<std::uint8_t*>(std::realloc(buffers_[slot],grown+padding_));
   if(!bigger)return false;
   buffers_[slot]=bigger;capacities_[slot]=grown;
  }
  std::memcpy(buffers_[slot],data,size);
  std::memset(buffers_[slot]+size,0,padding_);sizes_[slot]=size;times_[slot]=received;keyframes_[slot]=keyframe;++count_;return true;
 }
 Unit take(){
  if(!count_)return {};
  const auto slot=head_;std::swap(spare_,buffers_[slot]);std::swap(spareCapacity_,capacities_[slot]);head_=(head_+1)%capacity_;--count_;
  return {spare_,sizes_[slot],times_[slot]};
 }
private:
 static constexpr std::size_t initialBytes=256*1024;
 std::array<std::uint8_t*,32> buffers_{};
 std::array<std::size_t,32> sizes_{},capacities_{};std::array<std::uint64_t,32> times_{};
 std::array<bool,32> keyframes_{};
 std::uint8_t* spare_=nullptr;std::size_t spareCapacity_=0;unsigned capacity_=0,head_=0,count_=0;
 std::size_t limit_=0,padding_=0;
};
}
