#include "ContiguousKV.h"

#include <climits>
#include <cstddef>
#include <iostream>
#include <new>
#include <string>

using namespace std;

// 向上取整除法：tokenCount个Token需要多少个Block，前提是a>0、b>0
#define CEIL_DIV(a,b) (((a)-1)/(b)+1)
// 取较小值，用于计算一个Block实际写入的Token数
#define MIN_VAL(a,b) ((a)<(b)?(a):(b))
// 哈希多项式滚动的乘子
#define HASH_MULT 31u
// 紧凑循环宏：FOR(i,n)等价于for(int i=0;i<n;++i)
#define FOR(i,n) for(int i=0;i<(n);++i)

namespace {

// 多项式滚动哈希：h=h*31+字符，最后对桶数取模
size_t bucketIndex(const string& id,int bucketCount){
	size_t h=0;
	for(unsigned char ch:id){
		h=h*HASH_MULT+ch;
	}
	return h%static_cast<size_t>(bucketCount);
}

// 在同一条哈希链上按完整ID查找，哈希相同也必须比较完整字符串
Request* findInBucket(Request* head,const string& id){
	for(Request* cur=head;cur;cur=cur->hashNext){
		if(cur->id==id){
			return cur;
		}
	}
	return nullptr;
}

// 沿next链逐个释放逻辑Block节点
void deleteBlockNodes(BlockNode* node){
	while(node){
		BlockNode* next=node->next;
		delete node;
		node=next;
	}
}

// 把新节点接到链表尾部，链表为空时同时设置头尾指针
void appendNode(BlockNode*& head,BlockNode*& tail,BlockNode* node){
	node->next=nullptr;
	if(tail){
		tail->next=node;
	}
	else{
		head=node;
	}
	tail=node;
}

} // namespace

ContiguousKV::ContiguousKV(int blockCount,int blockSize):n_(blockCount>0?blockCount:0),s_(blockSize>0?blockSize:0),memory_(nullptr),buckets_(nullptr),bucketCount_(blockCount>0?blockCount:1){
	// 桶数取Block总数：活跃Request至少占1个Block，故请求数不超过Block数，平均链长不超过1
	memory_=new(nothrow) Block[n_];
	buckets_=new(nothrow) Request*[bucketCount_];
	for(int i=0;i<n_&&memory_;++i){
		memory_[i].owner.clear();
		memory_[i].used=0;
	}
	for(int i=0;i<bucketCount_&&buckets_;++i){
		buckets_[i]=nullptr;
	}
}

ContiguousKV::~ContiguousKV(){
	if(buckets_){
		for(int i=0;i<bucketCount_;++i){
			Request* req=buckets_[i];
			while(req){
				Request* next=req->hashNext;
				deleteBlockNodes(req->head);
				delete req;
				req=next;
			}
		}
	}
	delete[] buckets_;
	delete[] memory_;
}

bool ContiguousKV::allocate(const string& id,int tokenCount){
	if(!memory_||!buckets_||s_<=0||id.empty()||tokenCount<=0||lookup(id)){
		return false;
	}
	const int needed=CEIL_DIV(tokenCount,s_);
	if(needed>n_){
		return false;
	}
	// 首-fit：按物理编号从小到大扫描，选取起点编号最小的足够长连续空闲区间
	int start=-1;
	int run=0;
	for(int i=0;i<n_;++i){
		if(memory_[i].owner.empty()){
			if(run==0){
				start=i;
			}
			++run;
			if(run==needed){
				break;
			}
		}
		else{
			run=0;
		}
	}
	if(run<needed){
		return false;
	}
	// 先备齐Request与逻辑链表，任一节点申请失败都不改动物理内存
	Request* req=new(nothrow) Request;
	if(!req){
		return false;
	}
	req->id=id;
	req->tokenCount=tokenCount;
	req->head=nullptr;
	req->tail=nullptr;
	req->hashNext=nullptr;
	for(int i=0;i<needed;++i){
		BlockNode* node=new(nothrow) BlockNode;
		if(!node){
			deleteBlockNodes(req->head);
			delete req;
			return false;
		}
		node->index=start+i;
		appendNode(req->head,req->tail,node);
	}
	// 提交占用：前面所有Block填满，最后一个Block写入剩余Token
	int remain=tokenCount;
	for(BlockNode* node=req->head;node;node=node->next){
		memory_[node->index].owner=id;
		memory_[node->index].used=MIN_VAL(remain,s_);
		remain-=memory_[node->index].used;
	}
	const size_t bucket=bucketIndex(id,bucketCount_);
	req->hashNext=buckets_[bucket];
	buckets_[bucket]=req;
	return true;
}

bool ContiguousKV::append(const string& id,int newTokenCount){
	if(!memory_||!buckets_||s_<=0||newTokenCount<=0){
		return false;
	}
	const size_t bucket=bucketIndex(id,bucketCount_);
	Request* req=findInBucket(buckets_[bucket],id);
	if(!req||!req->tail||newTokenCount>INT_MAX-req->tokenCount){
		return false;
	}
	// 先消耗原最后一个Block的剩余容量，超出部分才需要新Block
	const int tailIndex=req->tail->index;
	const int tailFree=s_-memory_[tailIndex].used;
	if(newTokenCount<=tailFree){
		memory_[tailIndex].used+=newTokenCount;
		req->tokenCount+=newTokenCount;
		return true;
	}
	const int extra=newTokenCount-tailFree;
	const int needed=CEIL_DIV(extra,s_);
	// 连续策略只看原区间右侧紧邻的needed个Block：越界或有占用就整单失败，不另寻他处、不搬迁
	if(needed>n_-tailIndex-1){
		return false;
	}
	for(int i=1;i<=needed;++i){
		if(!memory_[tailIndex+i].owner.empty()){
			return false;
		}
	}
	// 先备齐新节点链，失败时原尾Block也保持不变
	BlockNode* newHead=nullptr;
	BlockNode* newTail=nullptr;
	for(int i=1;i<=needed;++i){
		BlockNode* node=new(nothrow) BlockNode;
		if(!node){
			deleteBlockNodes(newHead);
			return false;
		}
		node->index=tailIndex+i;
		appendNode(newHead,newTail,node);
	}
	// 提交：原尾Block填满，新Block依次写入，链表尾部接上新链
	memory_[tailIndex].used=s_;
	int remain=extra;
	for(BlockNode* node=newHead;node;node=node->next){
		memory_[node->index].owner=req->id;
		memory_[node->index].used=MIN_VAL(remain,s_);
		remain-=memory_[node->index].used;
	}
	req->tail->next=newHead;
	req->tail=newTail;
	req->tokenCount+=newTokenCount;
	return true;
}

const Request* ContiguousKV::lookup(const string& id)const{
	if(!buckets_){
		return nullptr;
	}
	return findInBucket(buckets_[bucketIndex(id,bucketCount_)],id);
}

bool ContiguousKV::free(const string& id){
	if(!buckets_||!memory_){
		return false;
	}
	const size_t bucket=bucketIndex(id,bucketCount_);
	// link始终指向“指向当前节点的指针的地址”，据此一次摘链
	Request** link=&buckets_[bucket];
	while(*link&&(*link)->id!=id){
		link=&(*link)->hashNext;
	}
	if(!*link){
		return false;
	}
	Request* req=*link;
	*link=req->hashNext;
	for(BlockNode* node=req->head;node;node=node->next){
		memory_[node->index].owner.clear();
		memory_[node->index].used=0;
	}
	deleteBlockNodes(req->head);
	delete req;
	return true;
}

void ContiguousKV::displayMemory()const{
	FOR(i,n_){
		if(i>0){
			cout<<' ';
		}
		if(memory_&&!memory_[i].owner.empty()){
			cout<<memory_[i].owner;
		}
		else{
			cout<<'-';
		}
	}
}

void ContiguousKV::displayRequest(const string& id)const{
	const Request* req=lookup(id);
	if(!req){
		cout<<"NOT FOUND";
		return;
	}
	int blockCount=0;
	for(const BlockNode* node=req->head;node;node=node->next){
		++blockCount;
	}
	cout<<req->tokenCount<<' '<<blockCount;
	for(const BlockNode* node=req->head;node;node=node->next){
		cout<<' '<<node->index;
	}
}
