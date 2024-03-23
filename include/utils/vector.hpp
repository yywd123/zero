#pragma once

namespace std {

//  来自https://blog.csdn.net/m0_74044018/article/details/132744051

template<class T>
class vector {
public:
	typedef T *iterator;
	typedef const T *const_iterator;

	vector() :
		_start(nullptr),
		_finish(nullptr),
		_endofstorage(nullptr) {
	}

	vector(const vector<T> &v) :
		_start(nullptr),
		_finish(nullptr),
		_endofstorage(nullptr) {
		reserve(v.capacity());
		for(const auto &e : v)
			push_back(e);
	}

	vector<T> &operator=(vector<T> v) {
		swap(v);
		return *this;
	}

	void swap(vector<T> &v) {
		std::swap(_start, v._start);
		std::swap(_finish, v._finish);
		std::swap(_endofstorage, v._endofstorage);
	}

	iterator begin() {
		return _start;
	}

	const_iterator begin() const {
		return _start;
	}

	iterator end() {
		return _finish;
	}

	const_iterator end() const {
		return _finish;
	}

	void reserve(size_t n) {
		if(n > capacity()) {
			size_t sz = size();
			T *tmp = new T[n];
			if(_start) {
				_iter(sz) {
					tmp[i] = _start[i];
				}
				delete[] _start;
			}
			_start = tmp;
			_finish = tmp + sz;
			_endofstorage = tmp + n;
		}
	}

	void resize(size_t n, const T &val = T()) {
		if(n < size()) {
			_finish = _start + n;
		} else {
			if(n > capacity()) {
				reserve(n);
			}
			while(_finish < _start + n) {
				*_finish = val;
				++_finish;
			}
		}
	}

	void push_back(const T &x) {
		if(_finish == _endofstorage) {
			size_t newcapacity = capacity() == 0 ? 2 : capacity() * 2;
			reserve(newcapacity);
		}
		*_finish = x;
		++_finish;
	}

	void pop_back() {
		--_finish;
	}

	void insert(iterator pos, const T &x) {
		if(_finish == _endofstorage) {
			size_t n = pos - _start;
			size_t newcapacity = capacity() == 0 ? 2 : capacity() * 2;
			reserve(newcapacity);
			pos = _start + n;
		}
		iterator end = _finish;
		while(end > pos) {
			*end = *(end - 1);
			--end;
		}
		*pos = x;
		++_finish;
	}

	iterator erase(iterator pos) {
		iterator it = pos + 1;
		while(it < _finish) {
			*(it - 1) = *it;
			++it;
		}
		--_finish;
		return pos;
	}

	T &operator[](size_t i) {
		return _start[i];
	}

	const T &operator[](size_t i) const {
		return _start[i];
	}

	size_t size() const {
		return _finish - _start;
	}

	size_t capacity() const {
		return _endofstorage - _start;
	}

	~vector() {
		if(_start) {
			delete[] _start;
			_start = _finish = _endofstorage = nullptr;
		}
	}

private:
	iterator _start;
	iterator _finish;
	iterator _endofstorage;
};
}	 // namespace std