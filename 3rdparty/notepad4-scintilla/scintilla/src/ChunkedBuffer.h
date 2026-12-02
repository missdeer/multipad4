// This file is part of MultiPad4. See License.txt for distribution terms.
#pragma once

#include <array>

namespace Scintilla::Internal {

// Byte storage only: position indexes continue to use their existing SplitVectors.
class ChunkedBuffer {
    static constexpr size_t leafSize = 32768;
    static constexpr size_t leafPayload = leafSize * 3 / 4;
    static constexpr size_t promotionSize = 1024*1024;
    struct Node {
        SplitVector<char> bytes;
        std::unique_ptr<Node> left, right;
        size_t total = 0;
        unsigned priority;
        Node(const char *data, size_t length, unsigned priority_) : priority(priority_) {
            bytes.ReAllocate(leafSize + 8);
            bytes.InsertFromArray(0, data, length); total=length;
        }
    };
    using Tree = std::unique_ptr<Node>;
    SplitVector<char> smallBuffer;
    Tree root;
    unsigned random = 134;
    mutable std::unique_ptr<char[]> linear;
    size_t linearCapacity = 0;
    const bool contiguousPointers;
    mutable bool linearValid = false;
    ptrdiff_t gapPosition = 0;
    mutable const Node *cachedNode = nullptr;
    mutable size_t cachedBegin = 0, cachedSize = 0;
    std::array<Node *,128> editPath{};
    size_t editDepth = 0, editBegin = 0, editSize = 0;
    unsigned distantEdits = 0;

    bool ShouldPromote(ptrdiff_t position) noexcept {
        const auto distance=position-smallBuffer.GapPosition();
        return smallBuffer.Length()>=promotionSize &&
            (distance>static_cast<ptrdiff_t>(promotionSize) || distance<-static_cast<ptrdiff_t>(promotionSize)) && ++distantEdits>=2;
    }

    Node *EditLeaf(size_t position) noexcept {
        if(editDepth && position>=editBegin && position<=editBegin+editSize) return editPath[editDepth-1];
        editDepth=0; Node *node=root.get(); size_t begin=0;
        while(node && editDepth<editPath.size()) {
            editPath[editDepth++]=node;
            const size_t leftSize=Size(node->left),own=node->bytes.Length();
            if(position<begin+leftSize) node=node->left.get();
            else if(position>begin+leftSize+own) { begin+=leftSize+own; node=node->right.get(); }
            else { editBegin=begin+leftSize; editSize=own; return node; }
        }
        editDepth=0; return nullptr;
    }

    static size_t Size(const Tree &tree) noexcept { return tree ? tree->total : 0; }
    static void Update(Node &node) noexcept { node.total=Size(node.left)+node.bytes.Length()+Size(node.right); }
    unsigned Priority() noexcept { random ^= random << 13; random ^= random >> 17; random ^= random << 5; return random; }
    static Tree Merge(Tree left, Tree right) noexcept {
        if (!left) return right;
        if (!right) return left;
        if(!left->left && !left->right && !right->left && !right->right && left->total+right->total<=leafPayload) {
            left->bytes.InsertFromArray(left->bytes.Length(),right->bytes.RangePointer(0,right->bytes.Length()),right->bytes.Length());
            Update(*left); return left;
        }
        if (left->priority > right->priority) { left->right=Merge(std::move(left->right),std::move(right)); Update(*left); return left; }
        right->left=Merge(std::move(left),std::move(right->left)); Update(*right); return right;
    }
    static std::pair<Tree,Tree> Split(Tree tree, size_t position, Tree spare) noexcept {
        if (!tree) return {};
        const size_t leftSize=Size(tree->left), own=tree->bytes.Length();
        if(position<leftSize) {
            auto pair=Split(std::move(tree->left),position,std::move(spare)); Update(*tree);
            return {std::move(pair.first),Merge(std::move(pair.second),std::move(tree))};
        }
        if(position>leftSize+own) {
            auto pair=Split(std::move(tree->right),position-leftSize-own,std::move(spare)); Update(*tree);
            return {Merge(std::move(tree),std::move(pair.first)),std::move(pair.second)};
        }
        if(position==leftSize) { Tree left=std::move(tree->left); Update(*tree); return {std::move(left),std::move(tree)}; }
        if(position==leftSize+own) { Tree right=std::move(tree->right); Update(*tree); return {std::move(tree),std::move(right)}; }
        const size_t offset=position-leftSize;
        spare->bytes.InsertValue(0,own-offset,0);
        tree->bytes.GetRange(spare->bytes.ElementPointer(0),offset,own-offset);
        Tree right=std::move(tree->right); tree->bytes.DeleteRange(offset,own-offset);
        Update(*tree); Update(*spare);
        return {std::move(tree),Merge(std::move(spare),std::move(right))};
    }
    void ReserveLinear(size_t length) {
		if (!contiguousPointers) return;
        if(length+sizeof(int)>linearCapacity) {
            const size_t capacity=length+length/4+sizeof(int);
            auto allocation=std::make_unique_for_overwrite<char[]>(capacity);
            linear=std::move(allocation); linearCapacity=capacity; linearValid=false;
        }
    }
    Tree Build(const char *data,size_t length) {
        Tree tree;
        for(size_t at=0;at<length;at+=leafPayload) tree=Merge(std::move(tree),std::make_unique<Node>(data+at,std::min(leafPayload,length-at),Priority()));
        return tree;
    }
    Tree Spare() {
        auto node=std::make_unique<Node>(nullptr,0,Priority()); node->bytes.ReAllocate(leafSize+8); return node;
    }
    void Promote(size_t newLength) {
        ReserveLinear(newLength);
        if (smallBuffer.Length()) {
            if (contiguousPointers) {
                smallBuffer.GetRange(linear.get(),0,smallBuffer.Length()); root=Build(linear.get(),smallBuffer.Length());
            } else {
                std::vector<char> bytes(smallBuffer.Length()); smallBuffer.GetRange(bytes.data(),0,bytes.size()); root=Build(bytes.data(),bytes.size());
            }
        }
        smallBuffer.DeleteAll(); linearValid=false;
    }
public:
    explicit ChunkedBuffer(bool contiguousPointers_=true) : contiguousPointers(contiguousPointers_) {}
    [[nodiscard]] ptrdiff_t Length() const noexcept { return root ? static_cast<ptrdiff_t>(root->total) : smallBuffer.Length(); }
    bool Chunked() const noexcept { return root!=nullptr; }
    size_t GetGrowSize() const noexcept { return smallBuffer.GetGrowSize(); }
    void SetGrowSize(size_t size) noexcept { smallBuffer.SetGrowSize(size); }
    void ReAllocate(size_t size) { if(root) ReserveLinear(size); else smallBuffer.ReAllocate(size); }
    void DeleteAll() noexcept { root.reset(); smallBuffer.DeleteAll(); linear.reset(); linearCapacity=0; linearValid=false; cachedNode=nullptr; editDepth=0; }
    struct Span { const char *data; size_t length; };
    Span SpanAt(size_t position) const noexcept {
        if(!root) {
            const size_t gap=smallBuffer.GapPosition();
            return {smallBuffer.ElementPointer(position), (position<gap ? gap : static_cast<size_t>(smallBuffer.Length()))-position};
        }
        if(cachedNode && position-cachedBegin<cachedSize) {
            const size_t at=position-cachedBegin,gap=cachedNode->bytes.GapPosition();
            return {cachedNode->bytes.ElementPointer(at),(at<gap ? gap : cachedSize)-at};
        }
        const Node *node=root.get();
        size_t at=position;
        while(node) {
            const size_t leftSize=Size(node->left),own=node->bytes.Length();
            if(at<leftSize) node=node->left.get();
            else if(at>=leftSize+own) { at-=leftSize+own; node=node->right.get(); }
            else {
                cachedNode=node; cachedBegin=position-(at-leftSize); cachedSize=own;
                at-=leftSize; const size_t gap=node->bytes.GapPosition();
                return {node->bytes.ElementPointer(at),(at<gap ? gap : own)-at};
            }
        }
        static constexpr char sentinel[sizeof(int)]{};
        return {sentinel,0};
    }
    Span SpanBefore(size_t position) const noexcept {
        if(!root) {
            const size_t gap=smallBuffer.GapPosition(), begin=position>gap ? gap : 0;
            return {smallBuffer.ElementPointer(begin),position-begin};
        }
        const Node *node=root.get(); size_t at=position-1;
        while(node) {
            const size_t leftSize=Size(node->left),own=node->bytes.Length();
            if(at<leftSize) node=node->left.get();
            else if(at>=leftSize+own) { at-=leftSize+own; node=node->right.get(); }
            else {
                at-=leftSize; const size_t gap=node->bytes.GapPosition(), begin=at>=gap ? gap : 0;
                return {node->bytes.ElementPointer(begin),at+1-begin};
            }
        }
        return {nullptr,0};
    }
    char operator[](ptrdiff_t position) const noexcept { return ValueAt(position); }
    char ValueAt(ptrdiff_t position) const noexcept {
        if(!root) return smallBuffer.ValueAt(position);
        return InRangeExclusive(position,Length()) ? *SpanAt(position).data : '\0';
    }
    void GetRange(char *destination,ptrdiff_t position,ptrdiff_t length) const noexcept {
        if(!root) { smallBuffer.GetRange(destination,position,length); return; }
        while(length>0) { const auto span=SpanAt(position); const size_t count=std::min<size_t>(length,span.length); assert(count); memcpy(destination,span.data,count); destination+=count; position+=count; length-=count; }
    }
    void InsertFromArray(ptrdiff_t position,const char *data,ptrdiff_t length) {
        if(!length) return;
        if(!root && !ShouldPromote(position)) { smallBuffer.InsertFromArray(position,data,length); return; }
        if(!root) Promote(Length()+length);
        ReserveLinear(Length()+length); linearValid=false; gapPosition=position+length; cachedNode=nullptr;
        if(Node *node=EditLeaf(position); node && editSize+length<=leafSize) {
            node->bytes.InsertFromArray(position-editBegin,data,length);
            for(size_t depth=0;depth<editDepth;++depth) editPath[depth]->total+=length;
            editSize+=length; return;
        }
        editDepth=0;
        Tree added=Build(data,length), spare=Spare();
        auto pair=Split(std::move(root),position,std::move(spare));
        root=Merge(Merge(std::move(pair.first),std::move(added)),std::move(pair.second));
    }
    void InsertValue(ptrdiff_t position,ptrdiff_t length,char value) {
        if(!length) return;
        if(!root && !ShouldPromote(position)) { smallBuffer.InsertValue(position,length,value); return; }
        if(!root) Promote(Length()+length);
        ReserveLinear(Length()+length); linearValid=false; cachedNode=nullptr; gapPosition=position+length;
        if(Node *node=EditLeaf(position); node && editSize+length<=leafSize) {
            node->bytes.InsertValue(position-editBegin,length,value);
            for(size_t depth=0;depth<editDepth;++depth) editPath[depth]->total+=length;
            editSize+=length; return;
        }
        editDepth=0;
        std::vector<char> values(leafSize,value);
        Tree added;
        for(size_t remaining=length;remaining;) {
            const size_t count=std::min(remaining,leafPayload);
            added=Merge(std::move(added),std::make_unique<Node>(values.data(),count,Priority())); remaining-=count;
        }
        Tree spare=Spare(); auto pair=Split(std::move(root),position,std::move(spare));
        root=Merge(Merge(std::move(pair.first),std::move(added)),std::move(pair.second));
    }
    void DeleteRange(ptrdiff_t position,ptrdiff_t length) {
        if(!root && !ShouldPromote(position)) { smallBuffer.DeleteRange(position,length); return; }
        if(!root) Promote(Length());
        if(!length) return;
        linearValid=false; gapPosition=position; cachedNode=nullptr;
        if(Node *node=EditLeaf(position); node && length<editSize && position+length<=editBegin+editSize) {
            node->bytes.DeleteRange(position-editBegin,length);
            for(size_t depth=0;depth<editDepth;++depth) editPath[depth]->total-=length;
            editSize-=length; return;
        }
        editDepth=0;
        Tree firstSpare=Spare(), secondSpare=Spare();
        auto pair=Split(std::move(root),position,std::move(firstSpare));
        auto tail=Split(std::move(pair.second),length,std::move(secondSpare));
        root=Merge(std::move(pair.first),std::move(tail.second));
    }
    const char *BufferPointer() const noexcept {
        assert(contiguousPointers);
        if(!root) return const_cast<SplitVector<char>&>(smallBuffer).BufferPointer();
        if(!linearValid) { GetRange(linear.get(),0,Length()); memset(linear.get()+Length(),0,sizeof(int)); linearValid=true; }
        return linear.get();
    }
    const char *RangePointer(ptrdiff_t position,ptrdiff_t length) const noexcept {
        if(!root) return const_cast<SplitVector<char>&>(smallBuffer).RangePointer(position,length);
        const auto span=SpanAt(position); if(static_cast<size_t>(length)<=span.length) return span.data;
        return BufferPointer()+position;
    }
    int CheckRange(const char *data,ptrdiff_t position,ptrdiff_t length) const noexcept {
        if(!root) return smallBuffer.CheckRange(data,position,length);
        while(length>0) { const auto span=SpanAt(position); const size_t count=std::min<size_t>(length,span.length); const int result=memcmp(data,span.data,count); if(result) return result; data+=count; position+=count; length-=count; } return 0;
    }
    ptrdiff_t GapPosition() const noexcept { return root ? gapPosition : smallBuffer.GapPosition(); }
    void Changed() noexcept { linearValid=false; }
    const SplitVector<char> &Small() const noexcept { return smallBuffer; }
};

}
