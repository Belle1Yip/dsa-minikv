#include "ContiguousKV.h"

#include <iostream>
#include <climits>
#include <cstddef>
#include <new>

namespace {

// 使用多项式哈希将完整 ID 映射到桶；查找时仍会比较完整字符串。
    std::size_t bucketIndex(const std::string& id, int bucketCount) {
        std::size_t hash=0;
        for (unsigned char ch : id) {
            hash=hash*31+ch;
        }
        return hash%static_cast<std::size_t>(bucketCount);
    }

    void deleteBlockNodes(BlockNode* node) {
        while (node) {
            BlockNode* next=node->next;
            delete node;
            node=next;
        }
    }
} // namespace

ContiguousKV::ContiguousKV(int blockCount, int blockSize)
    : n_(blockCount>0?blockCount:0),
      s_(blockSize>0?blockSize:0),
      memory_(nullptr),
      buckets_(nullptr),
      bucketCount_(blockCount>0?blockCount:1) {
    memory_=new (std::nothrow) Block[n_];
    buckets_=new (std::nothrow) Request*[bucketCount_];

    if (memory_) {
        for (int i=0; i<n_; ++i) {
            memory_[i].owner.clear();
            memory_[i].used=0;
        }
    }
    if (buckets_) {
        for (int i=0; i<bucketCount_; ++i) {
            buckets_[i]=nullptr;
        }
    }
}

ContiguousKV::~ContiguousKV() {
    if (buckets_) {
        for (int i=0; i<bucketCount_; ++i) {
            Request* request=buckets_[i];
            while (request) {
                Request* next=request->hashNext;
                deleteBlockNodes(request->head);
                delete request;
                request=next;
            }
        }
    }
    delete[] buckets_;
    delete[] memory_;
}

bool ContiguousKV::allocate(const std::string& id, int tokenCount) {
    if (!memory_||!buckets_||s_<=0||id.empty()||tokenCount<=0||
        lookup(id)) {
        return false;
    }

    // 正数下这样计算 ceil(tokenCount / s_)，不会因加 s_ - 1 而溢出。
    const int neededBlocks=(tokenCount-1)/s_+1;
    if (neededBlocks>n_) {
        return false;
    }

    // 按物理编号从小到大查找第一个足够长的连续空闲区间。
    int start=-1;
    int freeRun=0;
    for (int i=0; i<n_; ++i) {
        if (memory_[i].owner.empty()) {
            if (freeRun==0) {
                start=i;
            }
            ++freeRun;
            if (freeRun==neededBlocks) {
                break;
            }
        } 
        else {
            freeRun=0;
        }
    }
    if (freeRun<neededBlocks) {
        return false;
    }

    // 先准备请求记录和逻辑 Block 链表；资源不足时不改动物理内存。
    Request* request=new (std::nothrow) Request;
    if (!request) {
        return false;
    }
    request->id=id;
    request->tokenCount=tokenCount;
    request->head=nullptr;
    request->tail=nullptr;
    request->hashNext=nullptr;

    for (int i=0; i<neededBlocks; ++i) {
        BlockNode* node=new (std::nothrow) BlockNode;
        if (!node) {
            deleteBlockNodes(request->head);
            delete request;
            return false;
        }
        node->index=start+i;
        node->next=nullptr;
        if (request->tail) {
            request->tail->next=node;
        } 
        else {
            request->head=node;
        }
        request->tail=node;
    }

    // 请求和链表准备完整后再提交物理 Block 的占用状态。
    int remainingTokens=tokenCount;
    for (BlockNode* node=request->head; node; node=node->next) {
        memory_[node->index].owner=id;
        memory_[node->index].used=
            remainingTokens<s_?remainingTokens:s_;
        remainingTokens-=memory_[node->index].used;
    }

    const std::size_t bucket=bucketIndex(id, bucketCount_);
    request->hashNext=buckets_[bucket];
    buckets_[bucket]=request;
    return true;
}

bool ContiguousKV::append(const std::string& id, int newTokenCount) {
    if (!memory_||!buckets_||s_<=0||newTokenCount<=0) {
        return false;
    }

    const std::size_t bucket=bucketIndex(id, bucketCount_);
    Request* request=buckets_[bucket];
    while (request&&request->id!=id) {
        request=request->hashNext;
    }
    if (!request||!request->tail||
        newTokenCount>INT_MAX-request->tokenCount) {
        return false;
    }

    // 先用完末尾 Block 的剩余容量，仅为超出的 Token 申请新 Block。
    const int tailIndex=request->tail->index;
    const int tailFree=s_-memory_[tailIndex].used;
    const int extraTokens=
        newTokenCount>tailFree?newTokenCount-tailFree:0;
    if (extraTokens==0) {
        memory_[tailIndex].used+=newTokenCount;
        request->tokenCount+=newTokenCount;
        return true;
    }

    const int neededBlocks=(extraTokens-1)/s_+1;
    // 连续策略只允许使用原区间紧邻右侧的 Block，不搬迁也不另寻空闲区。
    if (tailIndex<0||tailIndex>=n_||
        neededBlocks>n_-tailIndex-1) {
        return false;
    }
    for (int i=1; i<=neededBlocks; ++i) {
        if (!memory_[tailIndex+i].owner.empty()) {
            return false;
        }
    }

    // 先建好新节点；无法完整准备时，原请求及物理内存保持不变。
    BlockNode* newHead=nullptr;
    BlockNode* newTail=nullptr;
    for (int i=1; i<=neededBlocks; ++i) {
        BlockNode* node=new (std::nothrow) BlockNode;
        if (!node) {
            deleteBlockNodes(newHead);
            return false;
        }
        node->index=tailIndex+i;
        node->next=nullptr;
        if (newTail) {
            newTail->next=node;
        } 
        else {
            newHead=node;
        }
        newTail=node;
    }

    memory_[tailIndex].used=s_;
    int remainingTokens=extraTokens;
    for (BlockNode* node=newHead; node; node=node->next) {
        memory_[node->index].owner=request->id;
        memory_[node->index].used=remainingTokens<s_?remainingTokens:s_;
        remainingTokens-=memory_[node->index].used;
    }
    request->tail->next=newHead;
    request->tail=newTail;
    request->tokenCount+=newTokenCount;
    return true;
}

const Request* ContiguousKV::lookup(const std::string& id) const {
    if (!buckets_) {
        return nullptr;
    }
    const std::size_t bucket=bucketIndex(id, bucketCount_);
    for (Request* request=buckets_[bucket]; request;
         request=request->hashNext) {
        if (request->id==id) {
            return request;
        }
    }
    return nullptr;
}

bool ContiguousKV::free(const std::string& id) {
    if (!buckets_||!memory_) {
        return false;
    }

    const std::size_t bucket=bucketIndex(id, bucketCount_);
    Request** link=&buckets_[bucket];
    while (*link&&(*link)->id!=id) {
        link=&(*link)->hashNext;
    }
    if (!*link) {
        return false;
    }

    Request* request=*link;
    *link=request->hashNext;
    for (BlockNode* node=request->head; node; node=node->next) {
        memory_[node->index].owner.clear();
        memory_[node->index].used=0;
    }
    deleteBlockNodes(request->head);
    delete request;
    return true;
}

void ContiguousKV::displayMemory() const {
    for (int i=0; i<n_; ++i) {
        if (i>0) {
            std::cout << ' ';
        }
        if (memory_&&!memory_[i].owner.empty()) {
            std::cout << memory_[i].owner;
        } 
        else {
            std::cout << '-';
        }
    }
}

void ContiguousKV::displayRequest(const std::string& id) const {
    const Request* request=lookup(id);
    if (!request) {
        std::cout << "NOT FOUND";
        return;
    }

    int blockCount=0;
    for (const BlockNode* node=request->head; node; node=node->next) {
        ++blockCount;
    }
    std::cout << request->tokenCount << ' ' << blockCount;
    for (const BlockNode* node=request->head; node; node=node->next) {
        std::cout << ' ' << node->index;
    }
}