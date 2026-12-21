#include "graphene/faiss_index.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <cassert>
using namespace graphene;
using Clock=std::chrono::steady_clock;
int main(){
 std::ifstream f("real/data",std::ios::binary);
 FaissVectorIndex h(100);
 auto next=[&](unsigned i){ Node n;n.id=i;n.vector.resize(100); if(!f.read((char*)n.vector.data(),400))std::abort();return n;};
 for(int i=0;i<80000;i++)assert(h.add(i,next(i).vector));
 std::vector<std::vector<Node>> batches(200);
 for(int i=0;i<20000;i++)batches[i/100].push_back(next(80000+i));
 auto q=batches.front()[0].vector;
 omp_set_num_threads(4);assert(h.search(q,10).size()==10);omp_set_num_threads(1);
 std::atomic<int> reads{0};
 std::jthread reader([&](std::stop_token stop){
   omp_set_num_threads(1);
   while(!stop.stop_requested()){
     auto hits=h.search(q,10);assert(hits.size()==10);std::unordered_set<unsigned> seen;
     for(auto& r:hits)assert(r.node_id<100000 && seen.insert(r.node_id).second);
     ++reads;std::this_thread::sleep_for(std::chrono::milliseconds(2));
   }
 });
 std::vector<double> ms;size_t peak=0;
 auto begin=Clock::now();
 for(auto& b:batches){
   auto start=Clock::now();
   assert(h.add_batch(b));
   ms.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
   if(ms.back()>10) std::cout<<"batch="<<ms.size()<<" ms="<<ms.back()<<" room_ms="<<benchmark_wait.count()/1e6<<std::endl;
   peak=std::max(peak,h.benchmark_buffered());assert(peak<=4096);
   assert(h.search(b.back().vector,1).at(0).node_id==b.back().id);
 }
 auto ack=Clock::now();
 while(h.benchmark_buffered() || h.benchmark_graph_size()!=100000){
   if(Clock::now()-begin>std::chrono::minutes(10))return 2;
   std::this_thread::sleep_for(std::chrono::milliseconds(10));
 }
 auto end=Clock::now();reader.request_stop();reader.join();std::sort(ms.begin(),ms.end());
 std::cout<<"reads="<<reads<<" peak="<<peak<<" p50="<<ms[99]<<" p95="<<ms[189]<<" max="<<ms.back()<<" over10ms="<<std::count_if(ms.begin(),ms.end(),[](double t){return t>10;})<<" ack_s="<<std::chrono::duration<double>(ack-begin).count()<<" drain_s="<<std::chrono::duration<double>(end-ack).count()<<std::endl;
}
