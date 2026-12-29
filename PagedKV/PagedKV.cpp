#include "PagedKV.h"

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

// 统计当前空闲Block总数
int countFreeBlocks(Block* memory,int n){
	int freeCount=0;
	FOR(i,n){
		if(memory[i].owner.empty()){
			++freeCount;
		}
	}
	return freeCount;
}

// 按物理编号从小到大扫描，收集needed个空闲Block的逻辑节点链（只建节点，不改物理内存）
// 成功返回链尾节点，链头经head传出；节点申请失败时返回nullptr并清理已建节点
BlockNode* collectFreeNodes(Block* memory,int n,int needed,BlockNode*& head){
	head=nullptr;
	BlockNode* tail=nullptr;
	int picked=0;
	for(int i=0;i<n&&picked<needed;++i){
		if(!memory[i].owner.empty()){
			continue;
		}
		BlockNode* node=new(nothrow) BlockNode;
		if(!node){
			deleteBlockNodes(head);
			head=nullptr;
			return nullptr;
		}
		node->index=i;
		appendNode(head,tail,node);
		++picked;
	}
	return tail;
}

} // namespace

PagedKV::PagedKV(int blockCount,int blockSize):n_(blockCount>0?blockCount:0),s_(blockSize>0?blockSize:0),memory_(nullptr),buckets_(nullptr),bucketCount_(blockCount>0?blockCount:1){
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

PagedKV::~PagedKV(){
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

bool PagedKV::allocate(const string& id,int tokenCount){
	if(!memory_||!buckets_||s_<=0||id.empty()||tokenCount<=0||lookup(id)){
		return false;
	}
	const int needed=CEIL_DIV(tokenCount,s_);
	// 分页策略不要求物理相邻，只看空闲Block总数是否足够
	if(countFreeBlocks(memory_,n_)<needed){
		return false;
	}
	// 按编号从小到大收集空闲Block；先建节点，失败时物理内存未动
	BlockNode* head=nullptr;
	BlockNode* tail=collectFreeNodes(memory_,n_,needed,head);
	if(!tail){
		return false;
	}
	Request* req=new(nothrow) Request;
	if(!req){
		deleteBlockNodes(head);
		return false;
	}
	req->id=id;
	req->tokenCount=tokenCount;
	req->head=head;
	req->tail=tail;
	req->hashNext=nullptr;
	// 提交占用：逻辑顺序即收集顺序，前面的Block填满，最后一个写入剩余Token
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

bool PagedKV::append(const string& id,int newTokenCount){
	if(!memory_||!buckets_||s_<=0||newTokenCount<=0){
		return false;
	}
	const size_t bucket=bucketIndex(id,bucketCount_);
	Request* req=findInBucket(buckets_[bucket],id);
	if(!req||!req->tail||newTokenCount>INT_MAX-req->tokenCount){
		return false;
	}
	// 先消耗原最后一个Block的剩余容量，超出部分才申请新Block
	const int tailIndex=req->tail->index;
	const int tailFree=s_-memory_[tailIndex].used;
	if(newTokenCount<=tailFree){
		memory_[tailIndex].used+=newTokenCount;
		req->tokenCount+=newTokenCount;
		return true;
	}
	const int extra=newTokenCount-tailFree;
	const int needed=CEIL_DIV(extra,s_);
	if(countFreeBlocks(memory_,n_)<needed){
		return false;
	}
	// 按编号从小到大取当前空闲Block，依次接到原链表末尾；总后才能提交，失败时原请求不变
	BlockNode* newHead=nullptr;
	BlockNode* newTail=collectFreeNodes(memory_,n_,needed,newHead);
	if(!newTail){
		return false;
	}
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

const Request* PagedKV::lookup(const string& id)const{
	if(!buckets_){
		return nullptr;
	}
	return findInBucket(buckets_[bucketIndex(id,bucketCount_)],id);
}

bool PagedKV::free(const string& id){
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

void PagedKV::displayMemory()const{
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

void PagedKV::displayRequest(const string& id)const{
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
